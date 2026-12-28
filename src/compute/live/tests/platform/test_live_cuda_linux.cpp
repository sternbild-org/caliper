// The Linux reader holds each slot until the stream finishes. The caller
// owns the pipe. A failed command returns an error or ends the child.
#include "compute/live/tests/live_fixture.h"
#include "compute/live/stream_slot.h"
#include "compute/device/cuda/cuda_driver.h"

#include <cuda_runtime_api.h>
#include <deque>
#include <map>
#include <optional>
#include <string_view>

bool prepare_digest();
bool launch_digest(cudaStream_t, const void*, size_t, uint64_t*);

using namespace live_test;

namespace {
uint64_t fnv1a(const void* data, size_t bytes) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a 64-bit offset basis, as in the kernel
    for (size_t i = 0; i < bytes; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ULL;
    return hash;
}

// One CUDA read held behind a host function on the reader stream. The producer
// and other readers can act before the kernels read the slot. The gate opens
// on release() or destruction. Each kernel returns the address it read and
// the digest of its span.
struct HeldRead {
    StreamSlot slot;
    uint64_t results[3][2] = {};
    uint64_t cpu[3] = {};
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    bool released = false;
    std::unique_ptr<Read> work;   // the last member: it drains before the gate goes

    ~HeldRead() { release(); }

    void release() {
        if (!std::exchange(released, true)) gate.set_value();
    }

    bool submit(const StreamSlot& input, void* stream) {
        slot = input;
        auto queue = static_cast<cudaStream_t>(stream);
        // The host function only waits for the gate. No CUDA call or timed
        // kernel decides when the read can start.
        auto hold = [](void* p) {
            auto* read = static_cast<HeldRead*>(p);
            read->opened.wait();
        };
        if (cudaLaunchHostFunc(queue, hold, this) != cudaSuccess) return false;
        size_t i = 0;
        for (auto span : {slot.payload, slot.aux, slot.stats}) {
            if (!launch_digest(queue, span.data, span.bytes, results[i++])) {
                release();
                return false;
            }
        }
        return true;
    }

    // Open the gate and wait for the kernels. Each kernel must have read the
    // reader's own address. The digests stay for the caller to compare.
    bool finish() {
        if (work->poll() != ReadStatus::Pending) return false;
        release();
        if (!work->wait() || work->poll() != ReadStatus::Complete) return false;
        size_t i = 0;
        for (auto span : {slot.payload, slot.aux, slot.stats}) {
            if (results[i][0] != reinterpret_cast<uintptr_t>(span.data)) return false;
            cpu[i++] = fnv1a(span.data, span.bytes);
        }
        return true;
    }
};

Viewer open_stream_viewer(const std::string& root, const std::string& token, std::string* error) {
    return caliper_test::attach(root, token, error, [](auto connection, std::string* why) {
        return open_stream_source(std::move(connection), why);
    });
}

// Use the same session and request pipe as the CPU fixture. Each view request
// holds a read. The producer can now turn the ring or unlink the view before
// "finish" lets the GPU access the pages. Only digests cross the pipe.
int cuda_session(const char* root, const char* token, int ordinal) {
    cudaStream_t stream = nullptr;
    int device = -1;
    if (cudaSetDevice(ordinal) != cudaSuccess || cudaGetDevice(&device) != cudaSuccess ||
        device != ordinal || cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess ||
        !prepare_digest()) return 1;
    std::string error;
    Viewer reader = open_stream_viewer(root, token, &error);
    if (!reader) return 1;
    std::map<uint64_t, uint64_t> last;
    std::deque<HeldRead> held;
    reader->heartbeat();
    std::cout << "ready " << getpid() << ' ' << device << std::endl;
    std::string name;
    while (std::getline(std::cin, name) && !name.empty()) {
        if (name == "finish") {
            if (held.empty() || !held.front().finish()) std::_Exit(1);
            const auto& done = held.front();
            std::cout << done.slot.key << ' ' << done.slot.snapshot.seq;
            for (size_t i = 0; i < 3; ++i) std::cout << ' ' << done.cpu[i] << ' ' << done.results[i][1];
            held.pop_front();  // release the claim before the producer checks
            std::cout << std::endl;
        } else if (name == "detach") {
            reader.reset();
            last.clear();
            std::cout << "detached" << std::endl;
        } else if (name == "attach") {
            reader = open_stream_viewer(root, token, &error);
            std::cout << (reader ? "attached" : "refused") << std::endl;
        } else if (name == "alive") {
            reader->heartbeat();
            std::cout << reader->producer_alive() << std::endl;
        } else {
            reader->heartbeat();
            std::optional<uint64_t> after;
            constexpr std::string_view prefix = "after ";
            if (name.rfind(prefix, 0) == 0) {
                const auto end = name.find(' ', prefix.size());
                after = std::stoull(name.substr(prefix.size(), end - prefix.size()));
                name.erase(0, end + 1);
            }
            const SourceView* view = reader.view(name);
            if (!view) {
                std::cout << "missing" << std::endl;
                continue;
            }
            auto& next = held.emplace_back();
            next.work = reader->read_slot(view->key, after.value_or(last[view->key]), stream,
                [&](const StreamSlot& slot, void* queue) {
                    return slot.device == device && queue == stream && next.submit(slot, queue);
                });
            if (!next.work) {
                if (next.slot.key) std::_Exit(1);  // a launch or event failed
                held.pop_back();
                std::cout << "pending" << std::endl;
                continue;
            }
            if (next.work->poll() != ReadStatus::Pending) std::_Exit(1);
            const auto& slot = next.slot;
            const auto& snap = slot.snapshot;
            last[view->key] = snap.seq;
            void* context = nullptr;
            if (caliper_host::cudadrv::host_api().cuCtxGetCurrent(&context)) std::_Exit(1);
            std::cout << "held " << slot.key << ' ' << snap.seq << ' ' << snap.slot << ' '
                      << (uintptr_t)context << ' ' << (uintptr_t)snap.host_base << ' ' << slot.segment_bytes;
            for (auto span : {slot.payload, slot.aux, slot.stats})
                std::cout << ' ' << (uintptr_t)span.data << ' ' << span.bytes;
            std::cout << std::endl;
        }
    }
    if (!held.empty()) std::_Exit(1);
    return cudaStreamDestroy(stream) == cudaSuccess ? 0 : 1;
}

}  // namespace

TEST_CASE("live/posix: a pending CUDA read keeps its claim and the connection after its source goes") {
    int ordinal = -1;
    if (cudaSetDevice(0) != cudaSuccess || cudaGetDevice(&ordinal) != cudaSuccess)
        CALIPER_SKIP_NO_GPU("no CUDA device for the reader");
    if (!caliper_host::cudadrv::query_device(ordinal).ats_access)
        CALIPER_SKIP_NO_GPU("the CUDA device lacks both pageable memory attributes");
    cudaStream_t stream = nullptr;
    REQUIRE(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess);
    struct StreamOwner {
        cudaStream_t stream;
        ~StreamOwner() { cudaStreamDestroy(stream); }
    } own{stream};
    REQUIRE(prepare_digest());

    Session test;
    Producer child(test);
    child.expect_reply();
    std::string error;
    Viewer reader = open_stream_viewer(test.root, test.token, &error);
    REQUIRE_MESSAGE(reader, error);
    const auto* points_view = reader.view("points");
    REQUIRE(points_view);
    const uint64_t key = points_view->key;
    // The series shares nothing with the claims. The first slot keeps its header mapped.
    std::shared_ptr<void> view;
    const CaliperLiveSegmentHeader* header = nullptr;
    auto claims = [&] {
        return std::make_pair(load_seqcst(&header->viewer_reading_slot), load_seqcst(&header->viewer_prev_slot));
    };

    auto held = std::make_unique<HeldRead>();
    held->work = reader->read_slot(key, 0, stream, [&](const StreamSlot& slot, void* queue) {
        return slot.device == ordinal && held->submit(slot, queue);
    });
    REQUIRE(held->work);
    REQUIRE(held->work->poll() == ReadStatus::Pending);
    view = held->slot.snapshot.memory.owner;   // outlives every mapping of the reader
    header = static_cast<const CaliperLiveSegmentHeader*>(held->slot.snapshot.host_base);
    const auto claimed = std::make_pair(held->slot.snapshot.slot, CALIPER_LIVE_SLOT_NONE);
    CHECK(claims() == claimed);
    // The producer turns the ring around the claimed slot.
    for (int i = 0; i < 2; ++i) {
        reader->heartbeat();
        child.send('p');
        child.expect_reply();
    }
    CHECK(load_seqcst(&header->published_slot) != claimed.first);
    CHECK(claims() == claimed);

    // The source goes first. The read keeps its claim and the connection, so
    // no reader in this or another process is admitted and clears the claim.
    reader.reset();
    CHECK(claims() == claimed);
    CHECK(listed_state(test) == SessionState::Viewed);
    child.send('v');
    child.expect_reply();
    CHECK_FALSE(caliper_test::connect(test.root, test.token, &error));
    CHECK(error.find("another viewer has it") != std::string::npos);
    CHECK(claims() == claimed);

    // The kernels read the slot only now. They see the claimed snapshot.
    REQUIRE(held->finish());
    const std::vector<float> payload(6, 11.0f), labels(2, 12.0f), stats(2, 11.0f);
    size_t i = 0;
    for (const auto* values : {&payload, &labels, &stats}) {
        const uint64_t expected = fnv1a(values->data(), values->size() * sizeof(float));
        CHECK(held->cpu[i] == expected);
        CHECK(held->results[i][1] == expected);
        ++i;
    }
    // Completion alone does not end the claim. The end of the read does.
    CHECK(claims() == claimed);
    CHECK(listed_state(test) == SessionState::Viewed);
    held.reset();
    CHECK(claims() == std::make_pair(CALIPER_LIVE_SLOT_NONE, CALIPER_LIVE_SLOT_NONE));
    CHECK_MESSAGE(caliper_test::connect(test.root, test.token, &error), error);
    child.send('q');
    CHECK(child.finish() == 0);
}

int run_cuda_reader(const char* root, const char* token, const char* ordinal) {
    return cuda_session(root, token, std::stoi(ordinal));
}
