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

// Use the same session and request pipe as the CPU fixture. Each view request
// holds a read. The producer can now turn the ring or unlink the view before
// "finish" lets the GPU access the pages. Only digests cross the pipe.
int cuda_session(const char* token, const char* file, int ordinal) {
    cudaStream_t stream = nullptr;
    int device = -1;
    if (cudaSetDevice(ordinal) != cudaSuccess || cudaGetDevice(&device) != cudaSuccess ||
        device != ordinal || cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess ||
        !prepare_digest()) return 1;
    std::string error;
    auto reader = open_stream_source(token, file, &error);
    if (!reader) return 1;
    std::vector<SourceView> views;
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
            views.clear();
            last.clear();
            std::cout << "detached" << std::endl;
        } else if (name == "attach") {
            reader = open_stream_source(token, file, &error);
            std::cout << (reader ? "attached" : "refused") << std::endl;
        } else if (name == "alive") {
            reader->heartbeat();
            std::cout << reader->producer_alive() << std::endl;
        } else {
            reader->heartbeat();
            reader->sync(&views);
            std::optional<uint64_t> after;
            constexpr std::string_view prefix = "after ";
            if (name.rfind(prefix, 0) == 0) {
                const auto end = name.find(' ', prefix.size());
                after = std::stoull(name.substr(prefix.size(), end - prefix.size()));
                name.erase(0, end + 1);
            }
            const auto view = std::find_if(views.begin(), views.end(), [&](const auto& v) { return v.name == name; });
            if (view == views.end()) {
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
SessionState listed_state(const Session& test) {
    std::vector<SessionEntry> entries;
    REQUIRE(list_runs(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    return session_state(entries[0]);
}

}  // namespace

TEST_CASE("live/posix: a pending CUDA read keeps its claim and the reader lock after its source goes") {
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
    const auto path = published_record(test);
    std::string error;
    auto reader = open_stream_source(test.token, path, &error);
    REQUIRE_MESSAGE(reader, error);
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    REQUIRE(views.size() == 2);
    const uint64_t key = views.at(0).key;
    // A mapping of the view header of its own outlives every reader mapping.
    const int fd = shm_open(seg_name(test.token, key).c_str(), O_RDONLY, 0);
    REQUIRE(fd >= 0);
    void* base = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    REQUIRE(base != MAP_FAILED);
    auto view = own_mapping(base, sizeof(CaliperLiveSegmentHeader));
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(base);
    auto claims = [&] {
        return std::make_pair(load_seqcst(&header->viewer_reading_slot), load_seqcst(&header->viewer_prev_slot));
    };

    auto held = std::make_unique<HeldRead>();
    held->work = reader->read_slot(key, 0, stream, [&](const StreamSlot& slot, void* queue) {
        return slot.device == ordinal && held->submit(slot, queue);
    });
    REQUIRE(held->work);
    REQUIRE(held->work->poll() == ReadStatus::Pending);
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

    // The source goes first. The read keeps its claim and the reader lock, so
    // no reader in this or another process is admitted and clears the claim.
    reader.reset();
    CHECK(claims() == claimed);
    CHECK(listed_state(test) == SessionState::Viewed);
    child.send('v');
    child.expect_reply();
    CHECK_FALSE(open_shm_source(test.token, nullptr, &error, nullptr));
    CHECK(error.find("one viewer per session") != std::string::npos);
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
    CHECK(listed_state(test) == SessionState::Running);
    CHECK(open_shm_source(test.token, nullptr, &error, nullptr));
    child.send('q');
    CHECK(child.finish() == 0);
}

int run_cuda_reader(const char* token, const char* file, const char* ordinal) {
    return cuda_session(token, file, std::stoi(ordinal));
}
