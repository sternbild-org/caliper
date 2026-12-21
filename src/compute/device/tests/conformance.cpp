#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <string>

namespace caliper::device {
DeviceAdapter* find_test(CaliperDeviceKind);
}

namespace {
using namespace caliper::device;

DeviceAdapter* adapter;
SegmentSpec spec;
std::string error;

// Different payloads in each direction expose a stale mapping or a local copy.
using Payload = std::array<unsigned char, 2>;
constexpr Payload request{'a', 'b'}, reply{'b', 'a'};

TEST_CASE("A registered adapter reports a named device for its public kind") {
    const auto devices = adapter->probe();
    REQUIRE_FALSE(devices.empty());
    CHECK_FALSE(devices.front().name.empty());
    CHECK(adapter->capabilities(spec.index).shared_segments);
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
    auto storage = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(storage, error);
    REQUIRE(adapter->copy_from_host(request.data(), *storage, error));
    // Select only the second element. Mutating the source then distinguishes
    // an alias from a staged copy without comparing addresses across devices.
    TensorMemory tensor{dlpack_type(adapter->kind()), spec.index, storage->data,
                        sizeof(request.front()), sizeof(request.back()), storage->memory.owner, 0,
                        storage->host_pointer, storage->bytes};
    auto view = adapter->wrap_tensor(tensor, error);
    REQUIRE_MESSAGE(view, error);
    REQUIRE(view->bytes == sizeof(request.back()));
    CHECK(view->memory.read_only);
    unsigned char value{};
    REQUIRE(adapter->copy_to_host(*view, &value, error));
    CHECK(value == request.back());
    REQUIRE(adapter->copy_from_host(reply.data(), *storage, error));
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
    REQUIRE(adapter->copy_from_host(request.data(), *buffer, error));
    CHECK(*static_cast<unsigned char*>(buffer->host_pointer) == request.front());
    if (adapter->capabilities(spec.index).buffer_handle) {
        REQUIRE(device.handle);
        auto resolved = adapter->native_device(nullptr, buffer->data);
        REQUIRE(resolved.handle);
        CHECK(resolved.identity == device.identity);
    }
}

TEST_CASE("An import refuses storage without an owner") {
    ExternalMemory memory;
    Payload data{};
    memory.handle = data.data();
    memory.size = data.size();
    CHECK_FALSE(adapter->import_memory(memory, spec.index, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("A failed submission cannot report a complete read") {
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    ReadSpec read{{}, nullptr, [](const Segment&, void*) { return false; }};
    CHECK_FALSE(adapter->read(*slot, read, error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("A synchronous adapter refuses an outstanding writer before submission") {
    if (adapter->capabilities(spec.index).stream_ordered) return;
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    bool submitted = false;
    ReadSpec read{{}, slot.get(), [&](const Segment&, void*) { return submitted = true; }};
    CHECK_FALSE(adapter->read(*slot, read, error));
    CHECK_FALSE(submitted);
}

TEST_CASE("A stream read retains the claimed pages until the completion event") {
    if (!adapter->capabilities(spec.index).stream_ordered) {
        CHECK_FALSE(adapter->create_stream(error));
        return;
    }
    auto context = adapter->activate(spec.index, error);
    REQUIRE_MESSAGE(context, error);
    auto stream = adapter->create_stream(error);
    REQUIRE_MESSAGE(stream, error);
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    std::weak_ptr<void> claim = slot->memory.owner;
    bool submitted = false;
    ReadSpec spec_read{{}, stream.get(), [&](const Segment& view, void* queue) {
        return submitted = queue == stream.get() && view.index == context->index;
    }};
    auto completion = adapter->read(*slot, spec_read, error);
    REQUIRE_MESSAGE(completion, error);
    slot.reset();
    REQUIRE(submitted);
    REQUIRE(completion->wait());
    CHECK_FALSE(claim.expired());
    completion.reset();
    CHECK(claim.expired());
}

TEST_CASE("A completed read includes all work on the claimed segment") {
    auto slot = adapter->create_segment(spec, error);
    REQUIRE_MESSAGE(slot, error);
    REQUIRE(adapter->copy_from_host(request.data(), *slot, error));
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
        if (!adapter->copy_from_host(request.data(), *slot, error)) return false;
        std::cout << "published" << std::endl;
        std::string response;
        if (!std::getline(std::cin, response) || response != "complete") return false;
    }
    Payload value{};
    if (!adapter->copy_to_host(*slot, value.data(), error) || value != (producer ? reply : request))
        return false;
    return producer || adapter->copy_from_host(reply.data(), *slot, error);
}
}  // namespace

int main(int argc, char** argv) {
    // round_trip.py passes the registered folder, segment name and role.
    if (argc != 4) return EXIT_FAILURE;
    const std::string folder = argv[1], role = argv[3];
    if (folder == "test_adapter") {
        adapter = find_test(CALIPER_DEV_CPU);
        if (adapter == find(CALIPER_DEV_CPU)) return EXIT_FAILURE;
    } else {
        for (const auto& row : device_kinds) {
            if (row.adapter != folder) continue;
            adapter = find(row.kind);
            if (!adapter || adapter->kind() != row.kind) return EXIT_FAILURE;
        }
    }
    if (!adapter || adapter->probe().empty()) {
        std::cerr << "No device for " << folder << '\n';
        return EXIT_FAILURE;
    }
    spec = {argv[2], sizeof(Payload), adapter->probe().front().index};
    if (role == "unit") return doctest::Context().run();
    if (round_trip(role == "producer")) return EXIT_SUCCESS;
    std::cerr << role << " failed to exchange the payload. " << error << '\n';
    return EXIT_FAILURE;
}
