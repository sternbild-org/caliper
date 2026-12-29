#include "compute/device/device_adapter.h"
#include "compute/live/live_stream_discovery.h"
#include "compute/live/platform/process_identity_linux.h"
#include "compute/live/stream_slot.h"
#include "compute/live/tests/live_fixture.h"
#include "../../../../../tests/support/platform/thread_state_linux.h"
#include <pthread.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
// Only the thread that sets a fault can consume it. Other clients also reserve pages.
static thread_local bool fail_reservation = false;   // the volume has no space
extern "C" int __real_posix_fallocate(int, off_t, off_t);
extern "C" int __wrap_posix_fallocate(int fd, off_t offset, off_t len) {
    live_test::reach(live_test::before_size);
    if (std::exchange(fail_reservation, false)) return ENOSPC;
    const int result = __real_posix_fallocate(fd, offset, len);
    live_test::reach(live_test::after_size);
    return result;
}

int run_cuda_reader(const char* root, const char* token, const char* ordinal);

namespace live_test {

const bool kForkKeepsDevice = true;

bool prepare_producer() {
    // Exercise proc stat parsing with parentheses and spaces in the process name.
    return prctl(PR_SET_NAME, "train ) ( test", 0, 0, 0) == 0;
}

pid_t fork_producer(char command, const std::function<void()>& work) {
    const auto child = [](void* run) -> int {
        (*static_cast<const std::function<void()>*>(run))();
        return 0;
    };
    void* run = const_cast<std::function<void()>*>(&work);
    if (command == 'f') {
        const pid_t pid = fork();
        if (pid) return pid;
        _exit(child(run));
    }
    // 'c' makes a child without the fork handlers, so it keeps the producer's open file
    // descriptions and their locks. ThreadSanitizer knows clone() of the C library, but no raw
    // system call. After such a call it compares the child with the threads of the producer,
    // which the child does not have. The child ends with the return of its function and calls no
    // _exit(), because AddressSanitizer does not know the stack of the child.
    pthread_attr_t usual;
    size_t size = 0;
    if (pthread_attr_init(&usual) != 0 || pthread_attr_getstacksize(&usual, &size) != 0) return -1;
    pthread_attr_destroy(&usual);
    const std::unique_ptr<char[]> stack(new char[size]);   // the child has its own copy
    return clone(child, stack.get() + size, SIGCHLD, run);
}

bool segments_have_no_name() {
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
}

bool reader_device(std::shared_ptr<void>&) { return true; }  // A CPU reader needs no device.

const SourceView* replaced_view(Viewer& reader, const Snapshot& held) {
    CHECK(held.device == CALIPER_DEV_CPU);
    CHECK(held.memory.kind == caliper::device::ExternalKind::HostMemory);
    CHECK(held.memory.handle == held.host_base);
    return reader.view("points");
}

std::vector<std::string> version_2_records(int32_t pid, const std::string& token) {
    return {kSessionPrefix + std::to_string(pid) + "-" + token + kRecordSuffix};
}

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

std::optional<int> extra_command(int argc, char** argv) {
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
        if (!list_runs(argv[2], &entries, nullptr)) return 1;
        for (const auto& item : entries)
            std::printf("%s %d %d %d\n", item.session.c_str(), item.pid, item.viewer_pid, (int)item.viewed);
        return 0;
    }
    if (argc == 4 && std::strcmp(argv[1], "--read-session") == 0) return read_session(argv[2], argv[3]);
    if (argc == 5 && std::strcmp(argv[1], "--read-cuda") == 0) return run_cuda_reader(argv[2], argv[3], argv[4]);
    return std::nullopt;
}

}  // namespace live_test

using namespace live_test;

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
    while (!fork_returned && !(fork_entered && caliper_test::thread_state(fork_tid) == 'S')) sched_yield();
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
