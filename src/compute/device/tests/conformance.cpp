#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../../tests/support/gpu_skip.h"

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"

#include "compute/device/tests/stream.h"

#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
using namespace caliper::device;

DeviceAdapter* adapter;
SegmentSpec spec;
std::string error;

// Different payloads in each direction expose a stale mapping or a local copy.
using Payload = std::array<unsigned char, 2>;
constexpr Payload request{'a', 'b'}, reply{'b', 'a'};

bool write_slot(Segment& slot, const Payload& bytes) {
    if (!slot.host_pointer || slot.memory.read_only || slot.bytes < bytes.size()) return false;
    std::memcpy(slot.host_pointer, bytes.data(), bytes.size());
    return true;
}

TEST_CASE("A registered adapter reports a named device for its public kind") {
    const auto devices = adapter->probe();
    REQUIRE_FALSE(devices.empty());
    CHECK_FALSE(devices.front().name.empty());
    CHECK(adapter->capabilities(spec.index).shared_segments);
}

TEST_CASE("Sensors refuse a negative ordinal and return only physical readings") {
    CHECK_FALSE(adapter->open_sensors(-1));
    auto sensors = adapter->open_sensors(spec.index);
    if (!adapter->capabilities(spec.index).sensors) {
        CHECK_FALSE(sensors);
        return;
    }
    REQUIRE(sensors);
    const auto values = sensors->sample();
    // Drivers expose different sets of counters. At least one must work.
    REQUIRE((values.utilization_percent || values.temperature_c || values.power_w));
    if (values.utilization_percent) {
        std::cout << "sys.gpu.util " << *values.utilization_percent << "%\n";
        CHECK(*values.utilization_percent >= 0);
        CHECK(*values.utilization_percent <= 100);
    }
    if (values.temperature_c) {
        std::cout << "sys.gpu.temp " << *values.temperature_c << " degC\n";
        CHECK(std::isfinite(*values.temperature_c));
    }
    if (values.power_w) {
        std::cout << "sys.gpu.power " << *values.power_w << " W\n";
        CHECK(std::isfinite(*values.power_w));
        CHECK(*values.power_w >= 0);
    }
}

TEST_CASE("An invalid session file cannot create or open a named segment") {
    // A failed file reservation must never redirect the writer to a new object.
    SegmentFile invalid{-1};
    auto borrowed = spec;
    borrowed.file = &invalid;
    CHECK_FALSE(adapter->create_segment(borrowed, error));
    borrowed.name.clear();
    CHECK_FALSE(adapter->open_segment(borrowed, error));
}

TEST_CASE("A registered pool refuses a stale allocation generation") {
    error.clear();
    auto pool = adapter->open_storage(spec.index, error);
    if (!pool) {
        CHECK_FALSE(error.empty());
        CHECK_FALSE(adapter->capabilities(spec.index).registered_storage);
        return;
    }
    // A scalar occupies one storage word and needs no shape or stride entries.
    auto owner = pool->allocate(sizeof(float), alignof(float), &error);
    REQUIRE_MESSAGE(owner, error);
    PoolView view;
    view.device_ordinal = spec.index;
    view.data = owner->info().device_base;
    view.byte_size = sizeof(float);
    PoolImport imported;
    REQUIRE_MESSAGE(pool->resolve(view, owner, alignof(float), &imported, &error), error);
    CHECK(imported.owner == owner);
    REQUIRE(imported.view.generation != 0);
    view.generation = imported.view.generation + 1;
    CHECK_FALSE(pool->resolve(view, owner, alignof(float), &imported, &error));
    CHECK_FALSE(imported.owner);
    owner.reset();
    REQUIRE_MESSAGE(pool->collect(&error), error);
    CHECK_MESSAGE(pool->close(&error), error);
}

TEST_CASE("A tensor view respects its offset and the advertised copy policy") {
    std::unique_ptr<Context> context;
    std::unique_ptr<Segment> storage;
    TensorMemory tensor{dlpack_type(adapter->kind()), spec.index, nullptr,
                        sizeof(request.front()), sizeof(request.back()), {}};
    const bool queued = adapter->capabilities(spec.index).stream_ordered;
    if (queued) {
        context = adapter->activate(spec.index, error);
        REQUIRE_MESSAGE(context, error);
        auto& fixture = tests::streams.at(adapter->kind());
        tensor.owner = fixture.allocate(request.size());
        REQUIRE(tensor.owner);
        tensor.data = tensor.owner.get();
        REQUIRE(fixture.write(tensor.data, request.data(), request.size()));
    } else {
        storage = adapter->create_segment(spec, error);
        REQUIRE_MESSAGE(storage, error);
        REQUIRE(write_slot(*storage, request));
        tensor.data = storage->data;
        tensor.owner = storage->memory.owner;
    }
    // Mutate only after wrap to distinguish an alias from a staged copy.
    auto view = adapter->wrap_tensor(tensor, error);
    REQUIRE_MESSAGE(view, error);
    REQUIRE(view->bytes == sizeof(request.back()));
    CHECK(view->memory.read_only);
    unsigned char value{};
    REQUIRE(adapter->copy_to_host(*view, &value, error));
    CHECK(value == request.back());
    if (queued) {
        REQUIRE(tests::streams.at(adapter->kind()).write(tensor.data, reply.data(), reply.size()));
    } else {
        REQUIRE(write_slot(*storage, reply));
    }
    storage.reset();
    tensor.owner.reset();
    REQUIRE(adapter->copy_to_host(*view, &value, error));
    CHECK(value == (adapter->capabilities(spec.index).wraps_in_place ? reply.back() : request.back()));
}

TEST_CASE("An anonymous buffer retains its device and its CPU view") {
    auto device = adapter->native_device(nullptr, nullptr);
    auto buffer = adapter->allocate(sizeof(request), device.handle.get(), error);
    REQUIRE_MESSAGE(buffer, error);
    REQUIRE(buffer->host_pointer);
    REQUIRE(write_slot(*buffer, request));
    CHECK(*static_cast<unsigned char*>(buffer->host_pointer) == request.front());
    if (description(adapter->kind())->supports(Export::NativeBuffer)) {
        REQUIRE(device.handle);
        auto resolved = adapter->native_device(nullptr, buffer->data);
        REQUIRE(resolved.handle);
        CHECK(resolved.identity == device.identity);
    }
}

TEST_CASE("Kind selection is exact and ambiguous requests fail") {
    CHECK(from_dlpack(dlpack_type(adapter->kind())) == adapter);
    unsigned matches = 0;
    for (const auto& row : device_kinds)
        if (row.supports(Export::HostMemory) && find(row.kind)) ++matches;
    auto* provider = select(Export::HostMemory, error);
    if (matches > 1) {
        CHECK_FALSE(provider);
        CHECK(error.find("Multiple") != std::string::npos);
    } else {
        CHECK(provider == find(CALIPER_DEV_CPU));
    }
}

TEST_CASE("A failed submission cannot report a complete read") {
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    ReadSpec read{{}, nullptr, [](const Segment&, void*) { return false; }};
    CHECK_FALSE(adapter->read(*slot, read, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("A read refuses an unresolved producer event before submission") {
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    bool submitted = false;
    ReadSpec read{{ExternalSync::Event, nullptr, 1}, nullptr,
                  [&](const Segment&, void*) { return submitted = true; }};
    CHECK_FALSE(adapter->read(*slot, read, error));
    CHECK_FALSE(submitted);
}

TEST_CASE("A read uses a supported stream or refuses the queue before submission") {
    if (!adapter->capabilities(spec.index).stream_ordered) {
        auto slot = adapter->create_segment(spec, error);
        REQUIRE_MESSAGE(slot, error);
        bool submitted = false;
        ReadSpec read{{}, slot.get(), [&](const Segment&, void*) { return submitted = true; }};
        CHECK_FALSE(adapter->read(*slot, read, error));
        CHECK_FALSE(submitted);
        return;
    }
    auto context = adapter->activate(spec.index, error);
    REQUIRE_MESSAGE(context, error);
    auto stream = adapter->create_stream(error);
    REQUIRE_MESSAGE(stream, error);
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    REQUIRE(write_slot(*slot, request));
    auto& fixture = tests::streams.at(adapter->kind());
    auto output = fixture.allocate(request.size());
    REQUIRE(output);
    REQUIRE(fixture.write(output.get(), reply.data(), reply.size()));
    std::weak_ptr<void> claim = slot->memory.owner;
    bool submitted = false;
    ReadSpec spec_read{{}, stream.get(), [&](const Segment& view, void* queue) {
        return submitted = queue == stream.get() && view.index == context->index &&
                           fixture.submit(output.get(), view.data, view.bytes, queue);
    }};
    auto completion = adapter->read(*slot, spec_read, error);
    REQUIRE_MESSAGE(completion, error);
    slot.reset();
    REQUIRE(submitted);
    REQUIRE(completion->wait());
    CHECK_FALSE(claim.expired());
    auto copied = adapter->wrap_tensor({dlpack_type(adapter->kind()), spec.index, output.get(),
                                        0, request.size(), output}, error);
    REQUIRE_MESSAGE(copied, error);
    Payload result{};
    REQUIRE(adapter->copy_to_host(*copied, result.data(), error));
    CHECK(result == request);
    completion.reset();
    CHECK(claim.expired());
}

TEST_CASE("A completed read includes all work on the claimed segment") {
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    REQUIRE(write_slot(*slot, request));
    Payload result{};
    ReadSpec read{{}, nullptr, [&](const Segment& input, void*) {
        return adapter->copy_to_host(input, result.data(), error);
    }};
    auto completion = adapter->read(*slot, read, error);
    REQUIRE_MESSAGE(completion, error);
    slot.reset();
    if (completion->poll() == ReadStatus::Complete) CHECK(result == request);
    REQUIRE(completion->wait());
    CHECK(completion->poll() == ReadStatus::Complete);
    CHECK(result == request);
}

bool round_trip(bool producer) {
    auto slot = producer ? adapter->create_segment(spec, error) : adapter->open_segment(spec, error);
    if (!slot) return false;
    if (producer) {
        if (!write_slot(*slot, request)) return false;
        std::cout << "published" << std::endl;
        std::string response;
        if (!std::getline(std::cin, response) || response != "complete") return false;
    }
    Payload value{};
    if (!adapter->copy_to_host(*slot, value.data(), error) || value != (producer ? reply : request))
        return false;
    return producer || write_slot(*slot, reply);
}
}  // namespace

int main(int argc, char** argv) {
    // round_trip.py passes the registered folder, segment name and role.
    if (argc != 4) return EXIT_FAILURE;
    const std::string folder = argv[1], role = argv[3];
    for (const auto& row : device_kinds) {
        if (row.adapter != folder) continue;
        adapter = find(row.kind);
        if (!adapter || adapter->kind() != row.kind) return EXIT_FAILURE;
    }
    if (!adapter) return EXIT_FAILURE;
    const auto devices = adapter->probe();
    // Hosted runners can compile a driver without a device. Missing registry
    // entries and failures on a required hardware lane must still fail.
    const auto* row = description(adapter->kind());
    const bool hardware = row->supports(Export::NativeBuffer) || row->supports(Export::Stream);
    if (devices.empty() || (hardware && caliper_test::force_no_gpu())) {
        std::cerr << "No device for " << folder << '\n';
        if (hardware && !caliper_test::require_gpu()) return caliper_test::kSkipExitCode;
        return EXIT_FAILURE;
    }
    spec = {argv[2], sizeof(Payload), devices.front().index};
    if (role == "unit") return doctest::Context().run();
    if (round_trip(role == "producer")) return EXIT_SUCCESS;
    std::cerr << role << " failed to exchange the payload. " << error << '\n';
    return EXIT_FAILURE;
}
