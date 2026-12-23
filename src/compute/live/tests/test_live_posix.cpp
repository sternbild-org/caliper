// The live session protocol through the real client and reader, without an app.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../../../../tests/support/gpu_skip.h"
#include "../../../../tests/support/live_viewer.h"
#include "../../../../tests/support/other_process.h"
#include "../../../../tests/support/test_proc.h"

#include "compute/device/device_adapter.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"
#ifdef __linux__
#include "compute/live/stream_slot.h"
#endif

#ifdef CALIPER_TEST_LIVE_CUDA
#include "compute/device/cuda/cuda_driver.h"

#include <cuda_runtime_api.h>
#include <chrono>
#include <deque>
#include <map>
#include <optional>
#include <string_view>

bool prepare_digest();
bool launch_digest(cudaStream_t, const void*, size_t, uint64_t*);
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <thread>
#include <utility>

#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
constexpr bool kForkKeepsDevice = false;    // a Metal buffer has no valid memory in a fork child
#else
#include <sys/prctl.h>
#include <sys/syscall.h>
constexpr bool kForkKeepsDevice = true;      // the buffers are plain mappings
#endif

using namespace caliper_live;
using caliper_test::transfer;
using caliper_test::Viewer;

// Runs one time, before or after the next new segment of this process gets its size.
static std::function<void()> before_size, after_size;
static bool fail_reservation = false;   // Linux only: the volume has no space
static void reach(std::function<void()>& point) {
    if (auto action = std::exchange(point, nullptr)) action();
}

// The program gives its own definitions of two system calls to the client that it contains.
#ifdef __APPLE__
static std::vector<std::string> segment_names;   // the name of each shm_open() call
extern "C" int shm_open(const char* name, int flags, ...) {
    va_list rest;
    va_start(rest, flags);
    const int mode = va_arg(rest, int);
    va_end(rest);
    static const auto real = reinterpret_cast<int (*)(const char*, int, ...)>(dlsym(RTLD_NEXT, "shm_open"));
    segment_names.push_back(name);
    return real(name, flags, mode);
}
extern "C" int ftruncate(int fd, off_t len) {
    static const auto real = reinterpret_cast<int (*)(int, off_t)>(dlsym(RTLD_NEXT, "ftruncate"));
    reach(before_size);
    const int result = real(fd, len);
    reach(after_size);
    return result;
}
#else
extern "C" int __real_posix_fallocate(int, off_t, off_t);
extern "C" int __wrap_posix_fallocate(int fd, off_t offset, off_t len) {
    reach(before_size);
    if (std::exchange(fail_reservation, false)) return ENOSPC;
    const int result = __real_posix_fallocate(fd, offset, len);
    reach(after_size);
    return result;
}
#endif

// True when no process can open a segment of this process by a name.
static bool segments_have_no_name() {
#ifdef __APPLE__
    const auto names = segment_names;
    return !names.empty() && std::all_of(names.begin(), names.end(), [](const std::string& name) {
        const int fd = shm_open(name.c_str(), O_RDWR, 0);
        if (fd >= 0) close(fd);
        return fd < 0 && errno == ENOENT;
    });
#else
    // The kernel marks each open file that has no name.
    int found = 0;
    for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
        std::error_code gone;   // the iterator's own descriptor
        const std::string target = std::filesystem::read_symlink(entry.path(), gone).string();
        if (target.rfind("/dev/shm/", 0) != 0) continue;
        ++found;
        if (target.find(" (deleted)") == std::string::npos) return false;
    }
    return found > 0;
#endif
}

namespace {

using Client = std::unique_ptr<CaliperLiveClient, decltype(&caliper_live_client_close)>;

struct Session {
    std::string root;
    std::string token;

    Session() {
        std::string path = (std::filesystem::temp_directory_path() / "caliper-live-posix-XXXXXX").string();
        REQUIRE(mkdtemp(path.data()) != nullptr);
        root = path;
        token = "a2-" + std::to_string(getpid()) + "-" + path.substr(path.size() - 6);
    }

    ~Session() {
        caliper_live_list_sessions_in(root.c_str(), nullptr, 0);
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

Client open_client(const char* root, const char* token) {
    CaliperLiveClientDesc desc{};
    desc.struct_size = sizeof desc;
    desc.data_dir = root;
    desc.session = token;
    return Client(caliper_live_client_open(&desc), caliper_live_client_close);
}

CaliperLiveViewDesc points(int64_t count) {
    CaliperLiveViewDesc d{};
    d.struct_size = sizeof d;
    d.name = "points";
    d.kind = CALIPER_LIVE_KIND_POINTS;
    d.dtype = CALIPER_DT_F32;
    d.ndim = 2;
    d.shape[0] = count;
    d.shape[1] = 3;
    d.aux_count = count;
    return d;
}

CaliperLiveSegmentInfo info(CaliperLiveSegment* segment) {
    CaliperLiveSegmentInfo i{};
    i.struct_size = sizeof i;
    caliper_live_segment_info(segment, &i);
    return i;
}

float* region(void* base, uint64_t offset) {
    return reinterpret_cast<float*>(static_cast<char*>(base) + offset);
}

bool publish(CaliperLiveSegment* segment, float value, uint64_t series_total = 0) {
    const int slot = caliper_live_segment_acquire(segment, nullptr);
    if (slot < 0) return false;
    const auto i = info(segment);
    if (i.viewer_reading_slot == (uint32_t)slot || i.viewer_prev_slot == (uint32_t)slot) return false;
    std::fill_n(region(i.host_ptr, i.slot_offset[slot]), i.payload_bytes / sizeof(float), value);
    if (i.aux_bytes)
        std::fill_n(region(i.host_ptr, i.aux_offset[slot]), i.aux_bytes / sizeof(float), value + 1);
    auto* stats = region(i.host_ptr, i.stats_offset[slot]);
    stats[0] = stats[1] = value;
    CaliperLivePublish p{};
    p.struct_size = sizeof p;
    p.stamp_ns = caliper_live_now_ns();
    p.series_total = series_total;
    if (i.kind == CALIPER_LIVE_KIND_POINTS) p.points_dims = 3;
    return caliper_live_segment_publish(segment, slot, &p) == 1;
}

int producer(const char* root, const char* token) {
#ifdef __linux__
    if (prctl(PR_SET_NAME, "train ) ( test", 0, 0, 0)) return 1;
#endif
    auto client = open_client(root, token);
    if (!client) return 1;
    auto d = points(2);
    auto* view = caliper_live_client_add_view(client.get(), &d);
    d.name = "series";
    d.kind = CALIPER_LIVE_KIND_SERIES;
    d.ndim = 1;
    d.shape[0] = 4;
    d.aux_count = 0;
    auto* series = caliper_live_client_add_view(client.get(), &d);
    if (!view || !series || !publish(view, 11) || !publish(series, 3, 4)) return 1;
    char reply = '!';
    char command;
    if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    while (transfer(STDIN_FILENO, &command, false)) {
        if (command == 'f' || command == 'c') {
#ifdef __linux__
            // 'c' makes a child without the fork handlers, so it keeps the
            // producer's open file descriptions and their locks.
            const pid_t worker = command == 'f' ? fork() : (pid_t)syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
#else
            const pid_t worker = fork();
#endif
            if (worker < 0) return 1;
            if (worker > 0) _exit(0);
            // Keep the inherited descriptors open until the test releases us.
            if (!transfer(STDOUT_FILENO, &reply, true)) _exit(1);
            transfer(STDIN_FILENO, &command, false);
            if (kForkKeepsDevice) client.reset();
            transfer(STDOUT_FILENO, &reply, true);   // a crash in the close gives no reply
            _exit(0);
        }
        if (command == 'q') return caliper_live_client_attached(client.get()) ? 1 : 0;
        if (command == 'v') {   // a second process must not be admitted as a viewer
            std::string error;
            if (caliper_test::connect(root, token, &error)) return 1;
        }
        if (command == 'n' && !segments_have_no_name()) return 1;
        if (command == 'x') {   // an orderly close
            client.reset();
            return transfer(STDOUT_FILENO, &reply, true) ? 0 : 1;
        }
        if (command == 'p' && (!caliper_live_client_attached(client.get()) || !publish(view, 22))) return 1;
        if (command == 'r') {
            caliper_live_segment_retain(view);
            const auto old = info(view);
            const bool ok = caliper_live_client_remove_view(client.get(), view) &&
                            *region(old.host_ptr, old.slot_offset[old.published_slot]) == 22;
            caliper_live_segment_release(view);
            if (!ok) return 1;
            d = points(3);
            view = caliper_live_client_add_view(client.get(), &d);
            if (!view || !publish(view, 33)) return 1;
        }
        if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    }
    return 1;
}

std::shared_ptr<void> reader_device();

// A viewer that reads one frame and then makes no heartbeat. Each command asks
// whether the frame still has the bytes that the viewer took.
int stalled_viewer(const char* root, const char* token) {
    const auto device = reader_device();
    std::string error;
    Viewer viewer = caliper_test::attach(root, token, device.get(), &error);
    const SourceView* view = viewer ? viewer.view("points") : nullptr;
    Snapshot held;
    if (!view || !viewer->take(view->key, 0, &held)) return 1;
    const float* frame = region(held.host_base, held.byte_offset);
    const float value = *frame;
    char reply = '!';
    char command;
    if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    while (transfer(STDIN_FILENO, &command, false)) {
        reply = *frame == value ? '!' : '?';
        if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    }
    return 0;
}

struct Producer : caliper_test::OtherProcess {
    explicit Producer(const Session& session, const char* role = "--produce")
        : OtherProcess(role, session.root, session.token) {}
};

std::shared_ptr<void> reader_device() {
#ifdef __APPLE__
    if (!caliper_test::force_no_gpu()) return caliper::device::require_adapter(caliper::device::Export::NativeBuffer).native_device(nullptr, nullptr).handle;
#endif
    return {};
}

Viewer open_viewer(const Session& test, void* device) {
    std::string error;
    Viewer viewer = caliper_test::attach(test.root, test.token, device, &error);
    REQUIRE_MESSAGE(viewer, error);
    return viewer;
}

std::string published_record(const Session& test) {
    CaliperLiveSessionInfo entry{};
    entry.struct_size = sizeof entry;
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &entry, 1) == 1);
    REQUIRE(entry.session == test.token);
    return entry.path;
}

SessionPaths files_of(const Session& test) { return session_paths(sessions_dir(test.root), test.token); }

// What the folder of the sessions holds, without the lock of the folder.
std::vector<std::string> session_files(const Session& test) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(sessions_dir(test.root)))
        if (entry.path().filename() != ".lock") names.push_back(entry.path().filename());
    return names;
}

int listed(const Session& test) { return caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0); }

SessionState listed_state(const Session& test) {
    std::vector<SessionEntry> entries;
    REQUIRE(list_sessions(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    return session_state(entries[0]);
}

// The control segment of a session, which a viewer receives. The viewer goes before the return.
std::shared_ptr<void> map_control(const Session& test) {
    std::string error;
    auto connection = caliper_test::connect(test.root, test.token, &error);
    REQUIRE_MESSAGE(connection, error);
    void* p = mmap(nullptr, ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, connection->control(), 0);
    REQUIRE(p != MAP_FAILED);
    return {p, [](void* at) { munmap(at, ctl_bytes()); }};
}

#ifdef CALIPER_TEST_LIVE_CUDA
// The same hang guard as READER_GUARD_S of sdk/python/tests/test_live_run.py.
constexpr auto kHangGuard = std::chrono::seconds(10);

uint64_t fnv1a(const void* data, size_t bytes) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a 64-bit offset basis, as in the kernel
    for (size_t i = 0; i < bytes; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ULL;
    return hash;
}

// One CUDA read held behind a host function on the reader stream. The producer
// and other readers can act before the kernels read the slot. The gate opens
// on release(), on destruction, or at the hang guard, so no failure blocks the
// stream. Each kernel returns the address it read and the digest of its span.
struct HeldRead {
    StreamSlot slot;
    uint64_t results[3][2] = {};
    uint64_t cpu[3] = {};
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    std::atomic<bool> expired{false};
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
            if (read->opened.wait_for(kHangGuard) != std::future_status::ready) read->expired = true;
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
        if (!work->wait() || work->poll() != ReadStatus::Complete || expired) return false;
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
int cuda_session(const char* root, const char* token, int ordinal) {
    cudaStream_t stream = nullptr;
    int device = -1;
    if (cudaSetDevice(ordinal) != cudaSuccess || cudaGetDevice(&device) != cudaSuccess ||
        device != ordinal || cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess ||
        !prepare_digest()) return 1;
    std::string error;
    auto open = [&] {
        return caliper_test::attach(root, token, &error, [](auto connection, std::string* why) {
            return open_stream_source(std::move(connection), why);
        });
    };
    Viewer reader = open();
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
            reader = open();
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
#endif

#ifdef __linux__
// Drive the regular CPU reader from a separate Python producer. A line names
// a view. The reply is "pending", or metadata followed by the claimed bytes.
int read_session(const char* root, const char* token) {
    std::string error;
    Viewer reader = caliper_test::attach(root, token, nullptr, &error);
    if (!reader) {
        std::cerr << error << '\n';
        return 1;
    }
    std::string name;
    for (std::cout << "ready" << std::endl; std::getline(std::cin, name);) {
        if (name.empty()) return 0;
        reader->heartbeat();
        const SourceView* view = reader.view(name);
        Snapshot snap;
        if (!view || !reader->take(view->key, 0, &snap)) {
            std::cout << "pending" << std::endl;
            continue;
        }
        const auto* base = static_cast<const char*>(snap.host_base);
        size_t payload_bytes = dtype_bytes(snap.dtype);
        for (int d = 0; d < snap.ndim; ++d) payload_bytes *= static_cast<size_t>(snap.shape[d]);
        const auto aux_bytes = snap.aux_count * sizeof(float);
        const auto stats_bytes = snap.stats_count * sizeof(float);
        std::cout << snap.seq << ' ' << snap.slot << ' ' << payload_bytes << ' ' << aux_bytes << ' '
                  << stats_bytes << ' ' << snap.points_dims << ' ' << snap.label_count << ' '
                  << snap.series_total << ' ' << snap.copied_bytes << '\n';
        std::cout.write(base + snap.byte_offset, payload_bytes);
        if (aux_bytes) std::cout.write(base + snap.aux_offset, aux_bytes);
        if (stats_bytes) std::cout.write(reinterpret_cast<const char*>(snap.stats), stats_bytes);
        std::cout.flush();
        reader->release_prev(view->key);
    }
    return std::cout ? 0 : 1;
}
#endif

}  // namespace

TEST_CASE("live/posix: discovery, snapshots and claims across processes") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    Producer child(test);
    child.expect_reply();
    CaliperLiveSessionInfo found{};
    found.struct_size = sizeof found;
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
    CHECK(found.pid == child.pid);
    CHECK(found.alive == 1);
    CHECK(found.view_count == 2);
    CHECK(found.compatible == 1);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(found.start_unix_ms <= unix_ms());
    SessionFile record;
    REQUIRE(read_session_file(found.path, &record));
    CHECK(record.proc_start_us == proc_start_us(child.pid));
    CHECK(record.proc_start_us > 0);
    child.send('n');
    child.expect_reply();
    auto reader = open_viewer(test, device.get());
    CHECK(reader->start_unix_ms() == found.start_unix_ms);
    // The connection holds the session before the first poll. A second process is
    // refused, and discovery does not offer the session.
    child.send('v');
    child.expect_reply();
    CHECK(listed_state(test) == SessionState::Viewed);
    reader->heartbeat();
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
    CHECK(found.viewer_pid == getpid());
    REQUIRE(reader.view("series"));   // the answers arrive in the order of the table
    const auto& views = reader.views;
    REQUIRE(views.size() == 2);
    const auto points_key = views.at(0).key;
    Snapshot series;
    REQUIRE(reader->take(views.at(1).key, 0, &series));
    CHECK(series.series_total == 4);
    const auto* series_header = static_cast<const CaliperLiveSegmentHeader*>(series.host_base);
    CHECK(load_seqcst(&series_header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);

    Snapshot first;
    REQUIRE(reader->take(points_key, 0, &first));
    CHECK(first.seq == 1);
    CHECK(first.stamp_ns > 0);
    CHECK(first.stamp_ns <= caliper_live_now_ns());
    CHECK(first.byte_offset % page_size() == 0);
    CHECK(first.aux_offset % 256 == 0);
    CHECK(*region(first.host_base, first.byte_offset) == 11);
    CHECK(*region(first.host_base, first.aux_offset) == 12);
    CHECK(first.stats[0] == 11);
    auto* header = static_cast<const CaliperLiveSegmentHeader*>(first.host_base);
    CHECK(load_seqcst(&header->viewer_reading_slot) == first.slot);

    reader->heartbeat();
    child.send('p');
    child.expect_reply();
    Snapshot next;
    REQUIRE(reader->take(points_key, first.seq, &next));
    CHECK(next.seq == 2);
    CHECK(*region(next.host_base, next.byte_offset) == 22);
    CHECK(load_seqcst(&header->viewer_prev_slot) == first.slot);
    CHECK(*region(first.host_base, first.byte_offset) == 11);
    reader->release_prev(points_key);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);

    child.send('r');
    child.expect_reply();
    child.send('n');
    child.expect_reply();
    CHECK(*region(next.host_base, next.byte_offset) == 22);
    REQUIRE(next.memory.handle);
    CHECK(next.memory.size == header->segment_bytes);
    CHECK(next.memory.read_only);
    CHECK(next.tensor().data == next.memory.handle);
    CHECK(next.auxiliary().data == next.memory.handle);
#ifdef __APPLE__
    CHECK(next.device == CALIPER_DEV_METAL);
    CHECK(next.memory.kind == caliper::device::ExternalKind::NativeBuffer);
    std::unique_ptr<const void, decltype(&CFRelease)> keep(CFRetain(next.memory.handle), CFRelease);
#else
    CHECK(next.device == CALIPER_DEV_CPU);
    CHECK(next.memory.kind == caliper::device::ExternalKind::HostMemory);
    CHECK(next.memory.handle == next.host_base);
#endif
    const auto* replaced = reader.view("points");
    REQUIRE(replaced);
#ifdef __APPLE__
    CHECK(*region(next.host_base, next.byte_offset) == 22);
#endif
    CHECK(replaced->key != points_key);
    Snapshot newest;
    REQUIRE(reader->take(replaced->key, 0, &newest));
    CHECK(newest.shape[0] == 3);
    CHECK(*region(newest.host_base, newest.byte_offset) == 33);

    reader.reset();
    child.send('q');
    CHECK(child.finish() == 0);
    CHECK(session_files(test).empty());
}

TEST_CASE("live/posix: a killed producer is a loss, and the viewer keeps its frame") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    Producer child(test);
    child.expect_reply();
    child.send('n');
    child.expect_reply();
    auto reader = open_viewer(test, device.get());
    const auto* view = reader.view("points");
    REQUIRE(view);
    Snapshot held;
    REQUIRE(reader->take(view->key, 0, &held));
    CHECK(reader->producer_alive());

    // The record goes first, so no part of the report can come from it. No list runs before the checks.
    REQUIRE(unlink(files_of(test).record.c_str()) == 0);
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    const int status = child.finish();
    REQUIRE(status >= 0);
    CHECK(WIFSIGNALED(status));
    CHECK_FALSE(reader->producer_alive());
    CHECK(reader->producer_lost());
    CHECK(*region(held.host_base, held.byte_offset) == 11);
    CHECK(*region(held.host_base, held.aux_offset) == 12);

    SUBCASE("the session list removes the files") {
        CHECK(lock_state(files_of(test).token) == LockState::Free);
        // The files of a producer that died while it wrote its record or its token.
        std::ofstream(files_of(test).record + kNewSuffix) << "{";
        std::ofstream(files_of(test).token + kNewSuffix);
        CHECK(listed(test) == 0);
        CHECK(session_files(test).empty());
    }
    SUBCASE("the next producer takes the token without a list") {
        auto next = open_client(test.root.c_str(), test.token.c_str());
        REQUIRE_MESSAGE(next, std::string(caliper_live_last_error()));
        auto d = points(2);
        auto* segment = caliper_live_client_add_view(next.get(), &d);
        REQUIRE(segment);
        REQUIRE(publish(segment, 5));
        // The earlier viewer has no way to the new session.
        std::vector<SourceView> stale;
        reader->sync(&stale);
        CHECK(reader->producer_lost());
        CHECK(info(segment).viewer_reading_slot == CALIPER_LIVE_SLOT_NONE);
        CHECK(listed_state(test) == SessionState::Running);
        auto other = open_viewer(test, device.get());
        CHECK(other.view("points"));
        CHECK(other->producer_alive());
        CHECK(*region(held.host_base, held.byte_offset) == 11);
    }
}

TEST_CASE("live/posix: a viewer gets a later view and sees a close as a close") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    Producer child(test);
    child.expect_reply();
    auto reader = open_viewer(test, device.get());
    const auto* view = reader.view("points");
    REQUIRE(view);
    const uint64_t first = view->key;
    reader->heartbeat();
    child.send('p');
    child.expect_reply();
    child.send('r');   // a view that the session did not have at the attach
    child.expect_reply();
    view = reader.view("points");
    REQUIRE(view);
    CHECK(view->key != first);
    Snapshot held;
    REQUIRE(reader->take(view->key, 0, &held));
    CHECK(held.shape[0] == 3);

    child.send('x');
    child.expect_reply();
    CHECK_FALSE(reader->producer_alive());
    CHECK(reader->producer_alive() == false);
    CHECK_FALSE(reader->producer_lost());
    CHECK(*region(held.host_base, held.byte_offset) == 33);
    CHECK(session_files(test).empty());
    CHECK(child.finish() == 0);
}

TEST_CASE("live/posix: a producer that dies while it opens leaves no segment name and no token") {
    for (const char* point : {"--die-before-size", "--die-after-size", "--die-after-view"}) {
        CAPTURE(point);
        for (const bool list : {false, true}) {
            Session test;
            Producer child(test, point);
            child.expect_reply();   // the segment has no name at this point
            const int status = child.finish();
            REQUIRE(WIFSIGNALED(status));
            REQUIRE(WTERMSIG(status) == SIGKILL);
            CHECK(lock_state(files_of(test).token) == LockState::Free);
            if (list) {
                CHECK(listed(test) == 0);
                CHECK(session_files(test).empty());
            }
            auto next = open_client(test.root.c_str(), test.token.c_str());
            REQUIRE_MESSAGE(next, std::string(caliper_live_last_error()));
            auto d = points(2);
            REQUIRE(caliper_live_client_add_view(next.get(), &d));
        }
    }
}

TEST_CASE("live/posix: a client that opens a taken token gets an error and the owner keeps the session") {
    Session test;
    // Stop the first client between its control segment and the first write.
    std::promise<void> reached, resume;
    before_size = [&] {
        reached.set_value();
        resume.get_future().wait();
    };
    std::string first_error;
    auto opening = std::async(std::launch::async, [&] {
        auto client = open_client(test.root.c_str(), test.token.c_str());
        first_error = caliper_live_last_error();
        if (std::exchange(before_size, nullptr)) reached.set_value();   // it failed before that point
        return client;
    });
    reached.get_future().wait();
    auto second = open_client(test.root.c_str(), test.token.c_str());
    const std::string second_error = caliper_live_last_error();
    // A token belongs to its data folder.
    Session other;
    auto elsewhere = open_client(other.root.c_str(), test.token.c_str());
    CHECK_MESSAGE(elsewhere, std::string(caliper_live_last_error()));
    resume.set_value();
    auto owner = opening.get();

    CHECK_FALSE(second);
    CHECK(second_error.find("in use") != std::string::npos);
    REQUIRE_MESSAGE(owner, first_error);
    auto d = points(2);
    CHECK(caliper_live_client_add_view(owner.get(), &d));
    CaliperLiveSessionInfo entry{};
    entry.struct_size = sizeof entry;
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), &entry, 1) == 1);
    CHECK(entry.alive == 1);
    CHECK(entry.view_count == 1);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(std::string(caliper_live_last_error()).find("in use by pid " + std::to_string(getpid())) != std::string::npos);
    owner.reset();
    CHECK(session_files(test).empty());
    CHECK(session_files(other).size() == 3);
}

TEST_CASE("live/posix: a token belongs to one producer until that producer dies") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto files = files_of(test);
    CHECK(published_record(test) == files.record);
    CHECK(lock_state(files.token) == LockState::Held);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(std::string(caliper_live_last_error()).find("in use") != std::string::npos);

    // A volume can ignore the case of a file name. A token never does.
    std::string capital = test.token;
    capital[0] = 'A';
    auto other = open_client(test.root.c_str(), capital.c_str());
    CHECK_MESSAGE(other, std::string(caliper_live_last_error()));
    CHECK(listed(test) == 2);
    other.reset();

    // The lock states the death, also when a new process has the PID of the producer.
    SessionFile record;
    REQUIRE(read_session_file(files.record, &record));
    record.pid = (int32_t)getpid();
    record.proc_start_us = proc_start_us(record.pid);
    std::string why;
    REQUIRE_MESSAGE(write_session_file(files.record, record, &why), why);
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    CHECK(lock_state(files.token) == LockState::Free);
    SUBCASE("the session list removes its files") {
        CHECK(listed(test) == 0);
        CHECK(session_files(test).empty());
    }
    SUBCASE("the next producer removes its files") {
        auto next = open_client(test.root.c_str(), test.token.c_str());
        CHECK_MESSAGE(next, std::string(caliper_live_last_error()));
        REQUIRE(read_session_file(files.record, &record));
        CHECK(record.views.empty());
    }
}

TEST_CASE("live/posix: a client without read permission on its files removes them") {
    Session test;
    REQUIRE(ensure_dir(sessions_dir(test.root)));
    const mode_t saved = umask(S_IRUSR);
    auto client = open_client(test.root.c_str(), test.token.c_str());
    umask(saved);
    REQUIRE(client);
    const std::string path = caliper_live_client_session_file(client.get());
    struct stat st{};
    REQUIRE(lstat(path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == S_IWUSR);
    client.reset();
    CHECK(session_files(test).empty());
}

TEST_CASE("live/posix: malformed ranges are rejected before a claim") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* segment = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(segment);
    REQUIRE(publish(segment, 7));
    auto* h = static_cast<CaliperLiveSegmentHeader*>(info(segment).host_ptr);
    const uint64_t stats_offset = h->stats_offset[0];
    const uint64_t payload_offset = h->slot_offset[0];
    auto control = map_control(test);
    auto& row = static_cast<CaliperLiveControl*>(control.get())->views[0];
    SUBCASE("offset addition would wrap") { h->stats_offset[0] = UINT64_MAX - 255; }
    SUBCASE("stats overlap the payload") { h->stats_offset[0] = payload_offset; }
    SUBCASE("stats overlap another slot") { h->stats_offset[0] = h->slot_offset[1]; }
    SUBCASE("stats are not float aligned") { ++h->stats_offset[0]; }
    SUBCASE("payload is not page aligned") { h->slot_offset[0] += sizeof(float); }
    SUBCASE("shape multiplication would wrap") {
        // 4 * N * 3 wraps to the original 24 bytes if overflow goes unchecked.
        row.shape[0] = (INT64_C(1) << 62) + 2;
        row.aux_count = 0;
    }
    {
        auto reader = open_viewer(test, device.get());
        CHECK_FALSE(reader.view("points"));
        CHECK(reader->producer_alive());
        CHECK(load_seqcst(&h->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    }
    row.shape[0] = d.shape[0];
    row.aux_count = d.aux_count;
    h->slot_offset[0] = payload_offset;
    // A writer can place the arrays one float past the usual padding.
    CHECK(stats_offset % 256 == 0);
    h->stats_offset[0] = stats_offset + sizeof(float);
    h->aux_offset[0] += sizeof(float);
    std::fill_n(region(h, h->stats_offset[0]), 2, 7.0f);
    std::fill_n(region(h, h->aux_offset[0]), d.aux_count, 8.0f);
    auto reader = open_viewer(test, device.get());
    const auto* view = reader.view("points");
    REQUIRE(view);
    Snapshot snapshot;
    REQUIRE(reader->take(view->key, 0, &snapshot));
    CHECK(*region(snapshot.host_base, snapshot.byte_offset) == 7);
    CHECK(snapshot.aux_offset == h->aux_offset[0]);
    CHECK(region(snapshot.host_base, snapshot.aux_offset)[1] == 8);
    CHECK(snapshot.stats == region(snapshot.host_base, h->stats_offset[0]));
    CHECK(snapshot.stats[1] == 7);
}

TEST_CASE("live/posix: a second viewer is refused while the first one holds a frame without a heartbeat") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* view = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(view);
    REQUIRE(publish(view, 5));
    Producer first(test, "--view");
    first.expect_reply();
    CHECK(caliper_live_client_attached(client.get()) == 0);
    CHECK(info(view).viewer_reading_slot != CALIPER_LIVE_SLOT_NONE);

    // The first viewer cannot run, so nothing but its open connection speaks for it.
    REQUIRE(kill(first.pid, SIGSTOP) == 0);
    REQUIRE(wait_for_child_stop(first.pid));
    std::string error;
    CHECK_FALSE(caliper_test::attach(test.root, test.token, device.get(), &error));
    CHECK(error.find("another viewer has it (pid " + std::to_string(first.pid) + ")") != std::string::npos);
    CHECK(listed_state(test) == SessionState::Viewed);
    // The producer writes each free slot, and the frame of the first viewer stays.
    CHECK(info(view).viewer_reading_slot != CALIPER_LIVE_SLOT_NONE);
    for (int i = 0; i < CALIPER_LIVE_SLOTS; ++i) CHECK(publish(view, 20.0f + i));
    REQUIRE(kill(first.pid, SIGCONT) == 0);
    first.send('?');
    char intact = 0;
    REQUIRE(transfer(first.fd, &intact, false));
    CHECK(intact == '!');

    // The end of the first process gives the session to the next viewer, with each claim free.
    REQUIRE(kill(first.pid, SIGKILL) == 0);
    REQUIRE(first.finish() >= 0);
    auto second = open_viewer(test, device.get());
    CHECK(info(view).viewer_reading_slot == CALIPER_LIVE_SLOT_NONE);
    CHECK(info(view).viewer_prev_slot == CALIPER_LIVE_SLOT_NONE);
    int32_t pid = 0;
    CHECK(caliper_live_client_viewer(client.get(), &pid, nullptr));
    CHECK(pid == getpid());
    CHECK(second.view("points"));
}

TEST_CASE("live/posix: two viewers that open at the same time do not both get the session") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    CHECK(listed_state(test) == SessionState::Running);
    std::promise<void> start;
    auto go = start.get_future().share();
    auto opener = [&] {
        std::string error;
        go.wait();
        return caliper_test::connect(test.root, test.token, &error);
    };
    auto first = std::async(std::launch::async, opener);
    auto second = std::async(std::launch::async, opener);
    start.set_value();
    auto one = first.get();
    auto two = second.get();
    REQUIRE((bool)one != (bool)two);
    CHECK(listed_state(test) == SessionState::Viewed);
    // The end of a connection is in front of the next one, so no wait is necessary.
    for (int i = 0; i < 3; ++i) {
        one.reset();
        two.reset();
        std::string error;
        one = caliper_test::connect(test.root, test.token, &error);
        CHECK_MESSAGE(one, error);
    }
}

TEST_CASE("live/posix: a viewer that leaves the protocol loses its connection and nobody else does") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::string path = files_of(test).socket;
    if (std::filesystem::is_symlink(path)) path = std::filesystem::read_symlink(path);   // a long path
    REQUIRE(path.size() < sizeof address.sun_path);
    std::strcpy(address.sun_path, path.c_str());
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    REQUIRE(fd >= 0);
    REQUIRE(connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0);
    const std::string noise(sizeof(SocketMessage), '?');
    REQUIRE(write(fd, noise.data(), noise.size()) == (ssize_t)noise.size());
    char byte;
    ssize_t n;
    do { n = read(fd, &byte, 1); } while (n == 1);   // the answer, then the end
    CHECK(n <= 0);
    close(fd);
    std::string error;
    CHECK_MESSAGE(caliper_test::connect(test.root, test.token, &error), error);
}

TEST_CASE("live/posix: a viewer of a stopped script waits and gets the session when the script runs again") {
    Session test;
    Producer child(test);
    child.expect_reply();
    REQUIRE(kill(child.pid, SIGSTOP) == 0);
    REQUIRE(wait_for_child_stop(child.pid));
    std::string error;
    auto connection = SessionConnection::open(test.root, test.token, &error);
    REQUIRE_MESSAGE(connection, error);
    CHECK(connection->answer(&error) == SessionConnection::Answer::Waiting);
    REQUIRE(kill(child.pid, SIGCONT) == 0);
    caliper_test::wait_for_producer(connection->descriptor());
    CHECK(connection->answer(&error) == SessionConnection::Answer::Admitted);
}

TEST_CASE("live/posix: a session without a live producer refuses a viewer with its reason") {
    Session test;
    std::string error;
    CHECK_FALSE(SessionConnection::open(test.root, test.token, &error));
    CHECK(error.find("no live session '" + test.token + "'") != std::string::npos);
    Producer child(test);
    child.expect_reply();
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    REQUIRE(std::filesystem::exists(files_of(test).socket));
    CHECK_FALSE(SessionConnection::open(test.root, test.token, &error));
    CHECK(error.find("its script has ended") != std::string::npos);
}

TEST_CASE("live/posix: the limit of open files is an error with a text on each side") {
    Session test;
    Producer child(test, "--file-limit");
    child.expect_reply();   // the session and its view are refused at the limit, and then the session opens
    std::string error;
    CHECK_FALSE(caliper_test::connect(test.root, test.token, &error));
    CHECK(error.find("no free file descriptor for a viewer") != std::string::npos);
    CHECK_FALSE(caliper_test::connect(test.root, test.token, &error));   // the spare descriptor came back
    CHECK(error.find("no free file descriptor for a viewer") != std::string::npos);
    child.send('+');
    child.expect_reply();
    auto connection = caliper_test::connect(test.root, test.token, &error);
    CHECK_MESSAGE(connection, error);
    connection.reset();
    child.send('q');
    CHECK(child.finish() == 0);

    // The other side: a viewer that has no descriptor for a socket, for the control or for a view.
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(client.get(), &d));
    Producer viewer(test, "--view-file-limit");
    viewer.expect_reply();
    CHECK(viewer.finish() == 0);
}

namespace {

struct Environment {
    Environment(const char* name, const std::string& value) : name(name) {
        if (const char* now = std::getenv(name)) saved = now, had = true;
        REQUIRE(setenv(name, value.c_str(), 1) == 0);
    }
    ~Environment() { had ? setenv(name, saved.c_str(), 1) : unsetenv(name); }
    const char* name;
    std::string saved;
    bool had = false;
};

}  // namespace

TEST_CASE("live/posix: a data folder with a long path keeps its socket in the temporary folder") {
    Session test;
    const std::string outer = test.root;
    struct Restore {   // the end of the session removes the outer folder
        Session& test;
        std::string root;
        ~Restore() { test.root = root; }
    } restore{test, outer};
    test.root = outer + "/" + std::string(sizeof(sockaddr_un::sun_path), 'd');
    REQUIRE(ensure_dir(test.root));
    const auto folder = [&] {   // the folder of the socket, which the link names
        REQUIRE(std::filesystem::is_symlink(files_of(test).socket));
        return std::filesystem::read_symlink(files_of(test).socket).parent_path();
    };
    std::string error;
    SUBCASE("a close removes the socket and its folder") {
        auto client = open_client(test.root.c_str(), test.token.c_str());
        REQUIRE_MESSAGE(client, std::string(caliper_live_last_error()));
        const auto made = folder();
        CHECK(std::filesystem::exists(made));
        CHECK_MESSAGE(caliper_test::connect(test.root, test.token, &error), error);
        client.reset();
        CHECK_FALSE(std::filesystem::exists(made));
    }
    SUBCASE("a close removes the socket after a person deleted the data folder") {
        auto client = open_client(test.root.c_str(), test.token.c_str());
        REQUIRE_MESSAGE(client, std::string(caliper_live_last_error()));
        const auto made = folder();
        std::filesystem::remove_all(test.root);   // the link goes with it
        client.reset();
        CHECK_FALSE(std::filesystem::exists(made));
        REQUIRE(ensure_dir(sessions_dir(test.root)));
    }
    SUBCASE("the session list removes the socket of a dead producer") {
        Producer child(test);
        child.expect_reply();
        const auto made = folder();
        CHECK_MESSAGE(caliper_test::connect(test.root, test.token, &error), error);
        REQUIRE(kill(child.pid, SIGKILL) == 0);
        REQUIRE(child.finish() >= 0);
        CHECK(std::filesystem::exists(made));
        CHECK(listed(test) == 0);
        CHECK_FALSE(std::filesystem::exists(made));
    }
    CHECK(session_files(test).empty());
    Environment temporary("TMPDIR", test.root);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(std::string(caliper_live_last_error()).find("Set TMPDIR to a shorter folder") != std::string::npos);
    CHECK(session_files(test).empty());
}

TEST_CASE("live/posix: the session list shows a running session of version 2 and leaves its record") {
    Session test;
    const auto dir = sessions_dir(test.root);
    REQUIRE(ensure_dir(dir));
    // The text of a record that a producer of version 2 wrote. Linux wrote the lock as a Boolean.
    const auto record = [&](const char* name, int32_t pid, const char* lock) {
        const std::string path = dir + "/" + name;
        std::ofstream(path) << "{\n  \"protocol\": 2,\n  \"pid\": " << pid
            << ",\n  \"proc_start_us\": " << proc_start_us(pid) << ",\n  \"record_lock\": " << lock
            << ",\n  \"session\": \"" << test.token << "\",\n  \"script\": \"old.py\",\n  \"start_unix_ms\": 1,\n"
            << "  \"views\": [\"loss\"],\n  \"segments\": [\"/" << test.token << "-ctl\"]\n}\n";
        return path;
    };
    const std::string running = record("session-1-running.json", (int32_t)getpid(), "true");
    ProcessFd owner([&] { return open(running.c_str(), O_WRONLY | O_CLOEXEC); });
    REQUIRE(flock(owner.get(), LOCK_EX | LOCK_NB) == 0);   // Linux: the proof that its producer runs
    const std::string dead = record("session-2-dead.json", INT32_MAX, "1");

    std::vector<SessionEntry> entries;
    REQUIRE(list_sessions(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].path == running);
    CHECK(entries[0].script == "old.py");
    CHECK(session_state(entries[0]) == SessionState::Incompatible);
    CHECK_FALSE(can_attach(entries[0]));
    CHECK(std::filesystem::exists(dead));
}

TEST_CASE("live/posix: a fork child of a viewer has no part in the session") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* segment = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(segment);
    REQUIRE(publish(segment, 5));
    auto first = open_viewer(test, device.get());
    const auto* view = first.view("points");
    REQUIRE(view);
    Snapshot held;
    REQUIRE(first->take(view->key, 0, &held));
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) {
        Snapshot stolen;
        const bool used = first->take(view->key, 0, &stolen);
        first->unclaim(view->key);
        if (kForkKeepsDevice) first.reset();
        _exit(used ? 1 : 0);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK((WIFEXITED(status) && WEXITSTATUS(status) == 0));
    CHECK(info(segment).viewer_reading_slot == held.slot);
    CHECK(first->producer_alive());
    std::string error;
    CHECK_FALSE(caliper_test::connect(test.root, test.token, &error));
    first.reset();
    CHECK_MESSAGE(caliper_test::connect(test.root, test.token, &error), error);
}

TEST_CASE("live/posix: a fork worker does not keep the session of its producer") {
    auto device = reader_device();
#ifdef __APPLE__
    if (!device) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
#endif
    Session test;
    Producer child(test);
    child.expect_reply();
    auto reader = open_viewer(test, device.get());
    REQUIRE(reader.view("points"));
    child.send('f');
    child.expect_reply();
    REQUIRE(child.finish() == 0);

    // The worker runs, but the fork handler closed its lock and its connection.
    CHECK(lock_state(files_of(test).token) == LockState::Free);
    CHECK_FALSE(reader->producer_alive());
    CHECK(reader->producer_lost());
    CHECK(listed(test) == 0);
    CHECK(session_files(test).empty());
    auto next = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(next);
    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(next.get(), &d));
    // The worker closes its inherited client where it can. The replacement keeps its files.
    child.send('q');
    child.expect_reply();
    CHECK(session_files(test).size() == 3);
    CHECK(listed_state(test) == SessionState::Running);
}

TEST_CASE("live/posix: the session directory lock needs no read access and no fork child keeps it") {
    Session test;
    const auto dir = sessions_dir(test.root);
    REQUIRE(ensure_dir(dir));
    const auto path = dir + "/record.json";
    {
        auto held = std::make_unique<SessionDirectoryLock>(path);
        REQUIRE(*held);
        CHECK_FALSE((bool)SessionDirectoryLock(path, false));
        int release[2], ready[2];
        REQUIRE(pipe(release) == 0);
        REQUIRE(pipe(ready) == 0);
        const pid_t pid = fork();
        REQUIRE(pid >= 0);
        if (!pid) {
            char byte = '!';
            close(release[1]);
            // fork returned, so the child's fork handler has run.
            if (write(ready[1], &byte, 1) != 1 || read(release[0], &byte, 1) != 0) _exit(1);
            _exit(0);
        }
        close(release[0]);
        char byte = 0;
        REQUIRE(read(ready[0], &byte, 1) == 1);
        close(ready[0]);
        close(ready[1]);
        held.reset();
        // The child still runs. A lock that it kept would refuse this attempt.
        CHECK((bool)SessionDirectoryLock(path, false));
        close(release[1]);
        REQUIRE(waitpid(pid, nullptr, 0) == pid);
    }
    if (geteuid() != 0) {
        // Write and search permission let the owner replace a known file.
        REQUIRE(chmod(dir.c_str(), S_IWUSR | S_IXUSR) == 0);
        auto client = open_client(test.root.c_str(), test.token.c_str());
        CHECK_MESSAGE(client, std::string(caliper_live_last_error()));
        auto d = points(2);
        if (client) CHECK(caliper_live_client_add_view(client.get(), &d));
        client.reset();
        REQUIRE(chmod(dir.c_str(), S_IRWXU) == 0);
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    }
}

#ifdef __linux__

TEST_CASE("live/posix: a child without fork handlers keeps the session of its producer") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto files = files_of(test);
    child.send('c');
    child.expect_reply();
    REQUIRE(child.finish() == 0);
    // The lock has a holder, so no result about a process permits the cleanup.
    CHECK(lock_state(files.token) == LockState::Held);
    CHECK(listed(test) == 1);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    // The child has the listener but no thread for it. A viewer gets no answer before the child ends.
    std::string error;
    auto connection = SessionConnection::open(test.root, test.token, &error);
    REQUIRE_MESSAGE(connection, error);
    CHECK(connection->answer(&error) == SessionConnection::Answer::Waiting);
    shutdown(child.fd, SHUT_RDWR);
    caliper_test::wait_for_producer(connection->descriptor());
    CHECK(connection->answer(&error) == SessionConnection::Answer::Refused);
    CHECK(error.find("its script has ended") != std::string::npos);
    while (lock_state(files.token) == LockState::Held) sched_yield();   // the rest of the exit
    CHECK(listed(test) == 0);
    CHECK(session_files(test).empty());
    CHECK(open_client(test.root.c_str(), test.token.c_str()));
}

TEST_CASE("live/posix: a stream source supplies a snapshot only through a read and keeps CPU series") {
    Session test;
    Producer child(test);
    child.expect_reply();
    std::string error;
    Viewer reader = caliper_test::attach(test.root, test.token, &error, [](auto connection, std::string* why) {
        return open_stream_source(std::move(connection), why);
    });
    REQUIRE_MESSAGE(reader, error);
    REQUIRE(reader.view("series"));
    const auto& views = reader.views;
    REQUIRE(views.size() == 2);
    Snapshot snap;
    CHECK_FALSE(reader->take(views[0].key, 0, &snap));
    CHECK_FALSE(reader->read_slot(views[0].key, 0, nullptr, {}));
    REQUIRE(reader->take(views[1].key, 0, &snap));
    CHECK(snap.series_total == 4);
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(snap.host_base);
    CHECK(load_seqcst(&header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
    reader.reset();
    child.send('q');
    CHECK(child.finish() == 0);
}

#ifdef CALIPER_TEST_LIVE_CUDA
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
    Viewer reader = caliper_test::attach(test.root, test.token, &error, [](auto connection, std::string* why) {
        return open_stream_source(std::move(connection), why);
    });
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
#endif

namespace {

// A fork from another thread, started while this thread is inside the open
// interval or the close interval of a lock descriptor. The window function
// returns when the fork has finished or when the fork thread sleeps. With the
// registry mutex around the interval, the fork thread sleeps on that mutex in
// its prepare handler. Without it, the fork finishes inside the interval and
// the child keeps the lock.
std::atomic<bool> fork_entered{false}, fork_returned{false};
std::atomic<pid_t> fork_tid{0}, fork_child{-1};
std::thread fork_thread;
int fork_ready[2], fork_release[2];

char thread_state(pid_t tid) {
    char path[64], text[512];
    std::snprintf(path, sizeof path, "/proc/self/task/%d/stat", (int)tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return 0;
    text[n] = '\0';
    const char* end = std::strrchr(text, ')');
    return end && end[1] == ' ' ? end[2] : 0;
}

void fork_in_window() {
    ProcessFd::window() = nullptr;   // one fork for one interval
    fork_thread = std::thread([] {
        fork_tid = (pid_t)syscall(SYS_gettid);
        const pid_t pid = fork();
        if (!pid) {
            char byte = '!';
            close(fork_release[1]);
            if (write(fork_ready[1], &byte, 1) != 1 || read(fork_release[0], &byte, 1) != 0) _exit(1);
            _exit(0);
        }
        fork_child = pid;
        fork_returned = true;
    });
    while (!fork_returned && !(fork_entered && thread_state(fork_tid) == 'S')) sched_yield();
}

void fork_in_lock_window(const std::string& dir, const std::string& path, bool at_open) {
    // This prepare handler runs before the registry's, which was registered first.
    static const int registered = pthread_atfork([] { fork_entered = true; }, nullptr, nullptr);
    REQUIRE(registered == 0);
    fork_entered = fork_returned = false;
    fork_child = -1;
    REQUIRE(pipe(fork_ready) == 0);
    REQUIRE(pipe(fork_release) == 0);
    auto opener = [&] { return open((dir + "/.lock").c_str(), O_WRONLY | O_CLOEXEC); };
    // A failed requirement must not leave a joinable thread for the next subcase.
    struct Join { ~Join() { if (fork_thread.joinable()) fork_thread.join(); } } join;
    {
        if (at_open) ProcessFd::window() = fork_in_window;
        ProcessFd lock(opener);
        REQUIRE(lock.get() >= 0);
        REQUIRE(flock(lock.get(), LOCK_EX | LOCK_NB) == 0);
        if (!at_open) ProcessFd::window() = fork_in_window;
    }
    fork_thread.join();
    REQUIRE(fork_child > 0);
    close(fork_release[0]);
    char byte = 0;
    REQUIRE(read(fork_ready[0], &byte, 1) == 1);
    // The child runs and holds no reference to the locked description.
    CHECK((bool)SessionDirectoryLock(path, false));
    close(fork_release[1]);
    close(fork_ready[0]);
    close(fork_ready[1]);
    REQUIRE(waitpid(fork_child, nullptr, 0) == fork_child);
}

}  // namespace

TEST_CASE("live/posix: a fork inside a lock interval does not keep the session directory lock") {
    Session test;
    const auto dir = sessions_dir(test.root);
    REQUIRE(ensure_dir(dir));
    const auto path = dir + "/record.json";
    REQUIRE((bool)SessionDirectoryLock(path));   // makes the lock file
    SUBCASE("a fork inside the open interval") { fork_in_lock_window(dir, path, true); }
    SUBCASE("a fork inside the close interval") { fork_in_lock_window(dir, path, false); }
}

TEST_CASE("live/posix: proc stat identity and allocation refusal") {
    const auto stat = "32 (train ) ( test\n) S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 253 24";
    CHECK(proc_stat_start_ticks(stat) == 253);
    CHECK(proc_start_us(getpid()) != 0);
    timespec boot{};
    REQUIRE(clock_gettime(CLOCK_BOOTTIME, &boot) == 0);
    CHECK(proc_start_us(getpid()) <= (uint64_t)boot.tv_sec * 1000000ull + boot.tv_nsec / 1000);

    Session test;
    fail_reservation = true;
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(std::string(caliper_live_last_error()).find(std::strerror(ENOSPC)) != std::string::npos);
    CHECK(session_files(test).empty());

    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    fail_reservation = true;
    CHECK(caliper_live_client_add_view(client.get(), &d) == nullptr);
    CHECK(std::string(caliper_live_last_error()).find(std::strerror(ENOSPC)) != std::string::npos);
    auto reader = open_viewer(test, nullptr);
    CHECK_FALSE(reader.view("points"));
    REQUIRE(caliper_live_client_add_view(client.get(), &d));
    CHECK(reader.view("points"));

    // A segment with a length and holes has no page backing for the claims.
    const int sparse = open("/dev/shm", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    REQUIRE(sparse >= 0);
    REQUIRE(ftruncate(sparse, (off_t)page_size()) == 0);
    caliper::device::SegmentFile file{sparse};
    std::string reason;
    CHECK_FALSE(caliper::device::find(CALIPER_DEV_CPU)->open_segment({{}, page_size(), 0, &file}, reason));
    close(sparse);
}

TEST_CASE("live/posix: stream discovery uses the record lock for ownership") {
    Session test;
    const std::string dir = streams_dir(test.root);
    REQUIRE(mkdir(dir.c_str(), 0700) == 0);
    char host[256] = {};
    REQUIRE(gethostname(host, sizeof host - 1) == 0);
    REQUIRE_FALSE(boot_id().empty());
    struct stat net{};
    REQUIRE(stat("/proc/thread-self/ns/net", &net) == 0);
    REQUIRE(net.st_ino != 0);
    const auto write_record = [&](const char* file, const char* session, const char* machine,
                                  int version, int pid, ProcessFd* owner = nullptr, mode_t mode = 0600,
                                  uint64_t net_ns = 0, const char* boot = nullptr) {
        const std::string path = dir + "/" + file;
        ProcessFd unused;
        ProcessFd& fd = owner ? *owner : unused;
        fd.open([&] { return open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode); });
        REQUIRE(fd.get() >= 0);
        REQUIRE(fchmod(fd.get(), mode) == 0);
        if (owner) REQUIRE(flock(fd.get(), LOCK_EX | LOCK_NB) == 0);
        const std::string text = "{\"version\":" + std::to_string(version) +
            ",\"pid\":" + std::to_string(pid) + ",\"host\":\"" + machine +
            "\",\"boot_id\":\"" + (boot ? boot : boot_id().c_str()) + "\",\"net_ns\":" +
            std::to_string(net_ns ? net_ns : net.st_ino) + ",\"session\":\"" + session +
            "\",\"start_unix_ms\":1,\"port\":54321,"
            "\"stream_url\":\"ws://127.0.0.1:54321/v3/stream?token=fixture\",\"views\":[\"loss\"]}";
        REQUIRE(write(fd.get(), text.data(), text.size()) == (ssize_t)text.size());
        return path;
    };

    ProcessFd first_owner, second_owner, replacement_owner;
    // Both producers have the same PID, which is absent in this namespace.
    constexpr int invisible_pid = INT32_MAX;
    const std::string first = write_record("first.json", "first", host, 2, invisible_pid, &first_owner);
    const std::string second = write_record("second.json", "second", host, 2, invisible_pid, &second_owner);
    const std::string replacement = write_record("second.tmp.v2.0000000000000001", "second", host,
                                                 2, invisible_pid, &replacement_owner);
    const std::string dead = write_record("dead.json", "dead", host, 2, getpid());
    const std::string interrupted = write_record("dead.tmp.v2.0000000000000002", "dead", host, 2, getpid());
    const std::string legacy = write_record("legacy.json", "legacy", host, 1, invisible_pid);
    const std::string legacy_temp = write_record("legacy.json.tmp.stopped", "legacy", host, 1, invisible_pid);
    const std::string other_host = std::string(host) + "-other";
    const std::string foreign = write_record("foreign.json", "foreign", other_host.c_str(), 2, getpid());
    const std::string foreign_temp = write_record("foreign.tmp.v2.0000000000000003", "foreign",
                                                  other_host.c_str(), 2, getpid());
    ProcessFd split_owner;
    const uint64_t other_net = (uint64_t)net.st_ino + 1;
    const std::string split = write_record("split.json", "split", host, 2, getpid(), &split_owner, 0600, other_net);
    const std::string split_temp = write_record("split.tmp.v2.0000000000000004", "split", host,
                                                2, getpid(), nullptr, 0600, other_net);
    const std::string prior_boot = write_record("prior-boot.json", "prior-boot", host, 2, getpid(),
                                                nullptr, 0600, 0, "different-boot");
    const std::string public_file = write_record("public.json", "public", host, 2, getpid(), nullptr, 0644);
    const std::string fifo = dir + "/fifo.json";
    REQUIRE(mkfifo(fifo.c_str(), 0600) == 0);

    std::vector<SessionEntry> entries;
    std::string error;
    REQUIRE(list_streams(test.root, &entries, &error));
    REQUIRE(entries.size() == 2);
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.session < b.session; });
    CHECK(entries[0].session == "first");
    CHECK(entries[1].session == "second");
    CHECK(entries[0].pid == invisible_pid);
    CHECK(entries[0].start_unix_ms == 1);
    CHECK(entries[0].view_count == 1);
    CHECK_FALSE(std::filesystem::exists(dead));
    CHECK_FALSE(std::filesystem::exists(interrupted));
    for (const auto& path : {legacy, legacy_temp, foreign, foreign_temp, split, split_temp,
                             prior_boot, public_file, fifo, replacement})
        CHECK(std::filesystem::exists(path));

    REQUIRE(rename(replacement.c_str(), second.c_str()) == 0);
    second_owner.close();
    first_owner.close();
    REQUIRE(list_streams(test.root, &entries, &error));
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].path == second);
    CHECK_FALSE(std::filesystem::exists(first));
    replacement_owner.close();
    REQUIRE(list_streams(test.root, &entries, &error));
    CHECK(entries.empty());
    CHECK_FALSE(std::filesystem::exists(second));
}

#endif

namespace {

// A producer that ends with a kill at one point of its open. The reply says that no name
// leads to its segment at that point.
int dying_producer(const char* point, const char* root, const char* token) {
    auto die = [] {
        char reply = segments_have_no_name() ? '!' : '?';
        transfer(STDOUT_FILENO, &reply, true);
        raise(SIGKILL);
    };
    if (!std::strcmp(point, "--die-before-size")) before_size = die;
    if (!std::strcmp(point, "--die-after-size")) after_size = die;
    auto client = open_client(root, token);
    after_size = die;
    auto d = points(2);
    caliper_live_client_add_view(client.get(), &d);
    return 1;
}

// Uses each free descriptor of this process, except `spare` of them.
std::vector<int> use_descriptors(size_t spare) {
    std::vector<int> used;
    for (int fd; (fd = dup(STDIN_FILENO)) >= 0;) used.push_back(fd);
    for (; spare && !used.empty(); --spare) { close(used.back()); used.pop_back(); }
    return used;
}
void release(std::vector<int>& used) {
    for (const int fd : used) close(fd);
    used.clear();
}
bool lower_limit() {
    struct rlimit limit{};
    if (getrlimit(RLIMIT_NOFILE, &limit) != 0) return false;
    limit.rlim_cur = 128;   // above what each test process has open, and quick to use up
    return setrlimit(RLIMIT_NOFILE, &limit) == 0;
}
bool names_limit(const std::string& text) {
    return text.find("limit of 128 open files") != std::string::npos && text.find("ulimit -n") != std::string::npos;
}

int limited_producer(const char* root, const char* token) {
    { auto ready = open_client(root, token); if (!ready) return 1; }   // the device opens its own files
    if (!lower_limit()) return 1;
    // Each open of the session can be the one without a descriptor.
    std::vector<int> used;
    Client client(nullptr, caliper_live_client_close);
    for (size_t spare = 0; !client; ++spare) {
        used = use_descriptors(spare);
        client = open_client(root, token);
        if (!client && !names_limit(caliper_live_last_error())) {
            std::cerr << caliper_live_last_error() << std::endl;
            return 1;
        }
        release(used);
        if (!client && std::filesystem::exists(session_paths(sessions_dir(root), token).token)) return 1;
    }
    used = use_descriptors(0);
    auto d = points(2);
    if (caliper_live_client_add_view(client.get(), &d) || !names_limit(caliper_live_last_error())) return 1;
    char reply = '!', command;
    if (!transfer(STDOUT_FILENO, &reply, true) || !transfer(STDIN_FILENO, &command, false)) return 1;
    release(used);
    if (!caliper_live_client_add_view(client.get(), &d)) return 1;
    if (!transfer(STDOUT_FILENO, &reply, true) || !transfer(STDIN_FILENO, &command, false)) return 1;
    return 0;
}

int limited_viewer(const char* root, const char* token) {
    if (!lower_limit()) return 1;
    std::string error;
    auto used = use_descriptors(0);
    if (SessionConnection::open(root, token, &error) || !names_limit(error)) return 1;
    release(used);
    used = use_descriptors(1);   // the socket, and nothing for the control
    if (caliper_test::connect(root, token, &error) || !names_limit(error)) return 1;
    release(used);
    auto connection = caliper_test::connect(root, token, &error);
    if (!connection) return 1;
    used = use_descriptors(0);
    connection->request(1);
    std::string reason;
    while (connection->open_requests() && !connection->ended()) {
        caliper_test::wait_for_producer(connection->descriptor());
        connection->receive([&](uint64_t, int file, const std::string& why) { if (file < 0) reason = why; });
    }
    char reply = names_limit(reason) && !connection->ended() ? '!' : '?';
    release(used);
    return transfer(STDOUT_FILENO, &reply, true) ? 0 : 1;
}

}  // namespace

REGISTER_LISTENER("caliper_case_counter", 0, caliper_test::CaseCounter);
int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 4 && std::strcmp(argv[1], "--produce") == 0) return producer(argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--view") == 0) return stalled_viewer(argv[2], argv[3]);
    if (argc == 4 && std::strncmp(argv[1], "--die-", 6) == 0) return dying_producer(argv[1], argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--file-limit") == 0) return limited_producer(argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--view-file-limit") == 0) return limited_viewer(argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--reclaim") == 0) {
        // For a run in another PID namespace: list, then try to take the token.
        const int found = caliper_live_list_sessions_in(argv[2], nullptr, 0);
        const bool opened = (bool)open_client(argv[2], argv[3]);
        std::printf("listed=%d opened=%d\n", found, (int)opened);
        return 0;
    }
#ifdef __linux__
    if (argc == 3 && std::strcmp(argv[1], "--list-streams") == 0) {
        std::vector<SessionEntry> entries;
        std::string error;
        if (!list_streams(argv[2], &entries, &error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        std::printf("listed=%zu\n", entries.size());
        for (const auto& e : entries) std::printf("session=%s pid=%d\n", e.session.c_str(), e.pid);
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--list-sessions") == 0) {
        std::vector<SessionEntry> entries;
        if (!list_sessions(argv[2], &entries, nullptr)) return 1;
        for (const auto& item : entries)
            std::printf("%s %d %d %d\n", item.session.c_str(), item.pid, item.viewer_pid, (int)item.viewed);
        return 0;
    }
    if (argc == 4 && std::strcmp(argv[1], "--read-session") == 0) return read_session(argv[2], argv[3]);
    if (argc == 5 && std::strcmp(argv[1], "--read-cuda") == 0) {
#ifdef CALIPER_TEST_LIVE_CUDA
        return cuda_session(argv[2], argv[3], std::stoi(argv[4]));
#else
        return caliper_test::require_gpu() ? 1 : caliper_test::kSkipExitCode;
#endif
    }
#endif
    caliper_test::test_program = argv[0];
    doctest::Context context(argc, argv);
    const int result = context.run();
    return context.shouldExit() ? result : caliper_test::finish(result);
}
