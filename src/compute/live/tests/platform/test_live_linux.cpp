#include "compute/live/tests/live_fixture.h"
#include "compute/live/platform/ownership_linux.h"
#include "compute/live/stream_slot.h"
#include <sys/prctl.h>
#include <sys/syscall.h>
// Only the thread that sets a fault can consume it. Other clients also reserve pages.
static thread_local bool fail_reservation = false;
enum class Interrupt { None, BeforeControl, AfterView };
static thread_local Interrupt interrupt = Interrupt::None;
extern "C" int __real_posix_fallocate(int, off_t, off_t);
extern "C" int __wrap_posix_fallocate(int fd, off_t offset, off_t len) {
    if (std::exchange(fail_reservation, false)) return ENOSPC;
    if (interrupt == Interrupt::BeforeControl) raise(SIGKILL);
    const int result = __real_posix_fallocate(fd, offset, len);
    if (!result && interrupt == Interrupt::AfterView) raise(SIGKILL);
    return result;
}

int run_cuda_reader(const char* token, const char* file, const char* ordinal);

namespace live_test {
char** spawn_environment() { return environ; }

bool prepare_producer() {
    // Exercise proc stat parsing with parentheses and spaces in the process name.
    return prctl(PR_SET_NAME, "train ) ( test", 0, 0, 0) == 0;
}

int producer_command(char command, char& reply, Client& client, const char* token) {
    if (command == 'f' || command == 'c') {
        // 'c' makes a child without the fork handlers, so it keeps the
        // producer's open file descriptions and their locks.
        const pid_t worker = command == 'f' ? fork() : (pid_t)syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
        if (worker < 0) return 1;
        if (worker > 0) _exit(0);
        // Keep the inherited descriptors open until the test releases us.
        if (!transfer(STDOUT_FILENO, &reply, true)) _exit(1);
        transfer(STDIN_FILENO, &command, false);
        client.reset();
        _exit(0);
    }
    if (command == 'v') {   // a second process must not be admitted as a reader
        std::string error;
        if (open_shm_source(token, nullptr, &error, nullptr)) return 1;
    }
    return 0;
}

bool reader_device(std::shared_ptr<void>&) { return true; }  // A CPU reader needs no device.
void check_record(const SessionFile& record) { CHECK(record.boot == boot_id()); }

void check_reader(const Session& test, Producer& child) {
    // The reader lock holds the session before the first poll. A second
    // process is refused, and discovery does not offer the session.
    child.send('v');
    child.expect_reply();
    std::vector<SessionEntry> listed;
    REQUIRE(list_runs(test.root, &listed, nullptr));
    REQUIRE(listed.size() == 1);
    CHECK(session_state(listed[0]) == SessionState::Viewed);
    CHECK_FALSE(can_attach(listed[0]));
}

void sync_removed(Source& reader, std::vector<SourceView>* views, const Snapshot& next) {
    CHECK(next.device == CALIPER_DEV_CPU);
    CHECK(next.memory.kind == caliper::device::ExternalKind::HostMemory);
    CHECK(next.memory.handle == next.host_base);
    REQUIRE(reader.sync(views));
}

void check_legacy_record(const std::string& path) {
    CHECK(std::filesystem::exists(path));  // No control proves ownership of the legacy record.
}

void check_replacement(Client& replacement, StreamDesc& d, const std::string& replacement_path,
                       const SessionFile& reused) {
    d.name = "another view";
    REQUIRE(caliper_live_client_add_view(replacement.get(), &d));
    SessionFile still_reused;
    REQUIRE(read_session_file(replacement_path, &still_reused));
    CHECK(still_reused.start_unix_ms == reused.start_unix_ms);
}

// Drive the regular CPU reader from a separate Python producer. A line names
// a view. The reply is "pending", or metadata followed by the claimed bytes.
int read_session(const char* token) {
    std::string error;
    auto reader = open_shm_source(token, nullptr, &error, nullptr);
    if (!reader) {
        std::cerr << error << '\n';
        return 1;
    }
    std::vector<SourceView> views;
    std::string name;
    for (std::cout << "ready" << std::endl; std::getline(std::cin, name);) {
        if (name.empty()) return 0;
        reader->heartbeat();
        reader->sync(&views);
        const auto view = std::find_if(views.begin(), views.end(), [&](const auto& v) { return v.name == name; });
        Snapshot snap;
        if (view == views.end() || !reader->take(view->key, 0, &snap)) {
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
            std::printf("%s %d %d %d %d\n", item.session.c_str(), item.pid, (int)item.alive,
                        item.viewer_pid, (int)item.viewed);
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--read-session") == 0) return read_session(argv[2]);
    if (argc == 5 && std::strcmp(argv[1], "--read-cuda") == 0) {
        return run_cuda_reader(argv[2], argv[3], argv[4]);
    }
    return std::nullopt;
}
}  // namespace live_test
using namespace live_test;
TEST_CASE("live/posix: producer death during Linux allocation leaves no orphan") {
    Session test;
    Interrupt point = Interrupt::None;
    SUBCASE("before control backing") { point = Interrupt::BeforeControl; }
    SUBCASE("after view backing") { point = Interrupt::AfterView; }
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) {
        if (point == Interrupt::BeforeControl) interrupt = point;
        auto client = open_client(test.root.c_str(), test.token.c_str());
        if (!client) _exit(1);
        interrupt = point;
        auto d = points(2);
        caliper_live_client_add_view(client.get(), &d);
        _exit(1);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    REQUIRE(WIFSIGNALED(status));
    REQUIRE(WTERMSIG(status) == SIGKILL);
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    auto next = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(next);
    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(next.get(), &d));
}

namespace {

struct MappedControl {
    explicit MappedControl(const std::string& token) {
        fd = shm_open(ctl_name(token).c_str(), O_RDWR, 0);
        REQUIRE(fd >= 0);
        void* p = mmap(nullptr, ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        REQUIRE(p != MAP_FAILED);
        mapping = own_mapping(p, ctl_bytes());
        ctl = static_cast<CaliperLiveControl*>(p);
    }
    ~MappedControl() { close(fd); }
    int fd = -1;
    std::shared_ptr<void> mapping;
    CaliperLiveControl* ctl = nullptr;
};

// A PID that no process has: what a producer's PID is in another PID namespace.
int32_t absent_pid() {
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) _exit(0);
    REQUIRE(waitpid(pid, nullptr, 0) == pid);
    REQUIRE(kill(pid, 0) < 0);
    REQUIRE(errno == ESRCH);
    return pid;
}

}  // namespace

TEST_CASE("live/posix: Linux records keep separate names and locks across producer versions") {
    Session test;
    const auto dir = sessions_dir(test.root);
    const auto pid = std::to_string(getpid());
    REQUIRE(ensure_dir(dir));
    const auto stem = dir + "/session-" + pid + "-";
    const auto first_path = stem + test.token + ".json";
    const auto temp = session_temp_path(first_path);
    const int abandoned = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    REQUIRE(abandoned >= 0);
    close(abandoned);
    auto first = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(first);
    CHECK(std::string(caliper_live_client_session_file(first.get())) == first_path);

    // A legacy producer of this PID can start after the new producer.
    SessionFile legacy;
    legacy.pid = (int32_t)getpid();
    legacy.protocol = CALIPER_LIVE_PROTOCOL_VERSION;
    legacy.session = "legacy";
    const auto legacy_path = dir + "/" + pid + ".json";
    REQUIRE(write_session_file(legacy_path, legacy, nullptr));
    SessionFile current;
    REQUIRE(read_session_file(first_path, &current));
    CHECK(current.session == test.token);

    const std::string token = ".json.tmp." + test.token.substr(test.token.size() - 6);
    const auto alternate = stem + token + ".json";
    REQUIRE(write_session_file(alternate, legacy, nullptr));
    const auto second_path = stem + token + "-1.json";
    auto second = open_client(test.root.c_str(), token.c_str());
    REQUIRE(second);
    CHECK(std::string(caliper_live_client_session_file(second.get())) == second_path);
    const auto borrowed = reinterpret_cast<uintptr_t>(caliper_live_client_session_file(second.get()));

    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 2);
    CHECK_FALSE(std::filesystem::exists(temp));
    CHECK(std::filesystem::exists(legacy_path));
    CHECK(std::filesystem::exists(alternate));
    for (const auto& path : {first_path, second_path}) {
        struct stat st{};
        REQUIRE(lstat(path.c_str(), &st) == 0);
        CHECK(session_record_lock(path, st) == LockState::Held);
    }

    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(second.get(), &d));
    CHECK(reinterpret_cast<uintptr_t>(caliper_live_client_session_file(second.get())) == borrowed);
    struct stat st{};
    REQUIRE(lstat(second_path.c_str(), &st) == 0);
    CHECK(session_record_lock(second_path, st) == LockState::Held);
    first.reset();
    CHECK_FALSE(std::filesystem::exists(first_path));
    CHECK(std::filesystem::exists(second_path));
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 1);
}

TEST_CASE("live/posix: Linux discovery uses the record lock only in its shared memory directory") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    SessionFile record;
    REQUIRE(read_session_file(path, &record));
    auto foreign = record;
    ++foreign.shm_dir_ino;
    const auto foreign_path = sessions_dir(test.root) + "/other-shm.json";
    REQUIRE(write_session_file(foreign_path, foreign, nullptr));
    REQUIRE(shm_unlink(ctl_name(test.token).c_str()) == 0);
    std::vector<SessionEntry> listed;
    REQUIRE(list_runs(test.root, &listed, nullptr));
    REQUIRE(listed.size() == 1);
    CHECK(listed[0].path == path);
    CHECK(listed[0].starting);
    CHECK(std::filesystem::exists(foreign_path));
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK(std::filesystem::exists(foreign_path));
    CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
}

TEST_CASE("live/posix: a fork worker does not keep the producer lock") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    child.send('f');
    child.expect_reply();
    REQUIRE(child.finish() == 0);

    {
        MappedControl control(test.token);
        // The worker runs, but the fork handler closed its lock descriptor.
        CHECK_FALSE(producer_lock_held(control.fd));
        struct stat st{};
        REQUIRE(lstat(path.c_str(), &st) == 0);
        CHECK(session_record_lock(path, st) == LockState::Free);
        // A competing cleanup must leave the record available for a retry.
        REQUIRE(ofd_try_lock(control.fd, kReclaimLockByte));
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
        CHECK(std::filesystem::exists(path));
        CHECK(shm_exists(ctl_name(test.token)));
        CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
        // Reproduce the instant after link and before the row and record commit.
        SessionFile record;
        REQUIRE(read_session_file(path, &record));
        record.views.clear();
        record.segments.resize(1);
        REQUIRE(write_session_file(path, record, nullptr));
        control.ctl->generation |= 1;
        control.ctl->views[0].state = CALIPER_LIVE_ENTRY_FREE;
    }
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
    auto next = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(next);
    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(next.get(), &d));
    // The worker closes its inherited client. The replacement keeps its names.
    child.send('q');
    char byte;
    CHECK(read(child.fd, &byte, 1) == 0);
    CHECK(shm_exists(ctl_name(test.token)));
    CHECK(shm_exists(seg_name(test.token, 1)));
}

TEST_CASE("live/posix: a held producer lock protects the session without a visible PID") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    const auto control_name = ctl_name(test.token);
    CaliperLiveSessionInfo found{};
    found.struct_size = sizeof found;

    SUBCASE("the producer runs and its PID has no process here") {
        // Two PID namespaces can share a user and /dev/shm. Give the control
        // and the record a PID that kill() reports as ESRCH in this process.
        const int32_t hidden = absent_pid();
        MappedControl control(test.token);
        control.ctl->client_pid = hidden;
        SessionFile record;
        REQUIRE(read_session_file(path, &record));
        record.pid = hidden;
        REQUIRE(write_session_file(path, record, nullptr));

        REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
        CHECK(found.alive == 1);
        CHECK(found.view_count == 2);
        CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
        CHECK(std::string(caliper_live_last_error()).find("in use") != std::string::npos);
        CHECK(reclaim_shm_session(test.token) == false);
        CHECK(std::filesystem::exists(path));
        CHECK(shm_exists(control_name));
        CHECK(shm_exists(seg_name(test.token, 1)));
        CHECK(shm_exists(seg_name(test.token, 2)));
        auto reader = open_reader(test, nullptr);
        CHECK(reader->producer_alive());
        // The producer still serves its session.
        reader->heartbeat();
        child.send('p');
        child.expect_reply();

        // The view headers hold the producer's own PID. Restore the pair
        // so that the cleanup below can match the views to the control.
        control.ctl->client_pid = child.pid;
        record.pid = child.pid;
        REQUIRE(write_session_file(path, record, nullptr));
        REQUIRE(kill(child.pid, SIGKILL) == 0);
        REQUIRE(child.finish() >= 0);
        CHECK_FALSE(reader->producer_alive());
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
        CHECK_FALSE(std::filesystem::exists(path));
        CHECK_FALSE(shm_exists(control_name));
        CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    }

    SUBCASE("the producer is dead and a child without fork handlers holds its lock") {
        child.send('c');
        child.expect_reply();
        REQUIRE(child.finish() == 0);
        {
            MappedControl control(test.token);
            CHECK(producer_lock_held(control.fd));
        }
        struct stat st{};
        REQUIRE(lstat(path.c_str(), &st) == 0);
        CHECK(session_record_lock(path, st) == LockState::Held);
        // The lock has a holder, so no PID result permits the cleanup.
        REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
        CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
        CHECK(std::filesystem::exists(path));
        CHECK(shm_exists(control_name));
        CHECK(shm_exists(seg_name(test.token, 1)));
        // The session becomes reclaimable when the last holder exits.
        shutdown(child.fd, SHUT_RDWR);
        while (producer_lock_held(MappedControl(test.token).fd)) sched_yield();
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
        CHECK_FALSE(std::filesystem::exists(path));
        CHECK_FALSE(shm_exists(control_name));
        CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
        CHECK(open_client(test.root.c_str(), test.token.c_str()));
    }
}

TEST_CASE("live/posix: the reader lock admits one reader without a heartbeat") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* view = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(view);
    REQUIRE(publish(view, 5));
    MappedControl control(test.token);
    // Simulate the heartbeat a previous reader left when it died.
    store_release(&control.ctl->viewer_pid, absent_pid());
    store_release(&control.ctl->viewer_heartbeat_ns, now_ns());
    auto first = open_reader(test, nullptr);
    CHECK(load_acquire(&control.ctl->viewer_pid) == 0);
    CHECK(load_acquire(&control.ctl->viewer_heartbeat_ns) == 0);
    std::string error;
    CHECK_FALSE(open_shm_source(test.token, nullptr, &error, nullptr));
    CHECK(error.find("one viewer per session") != std::string::npos);
    std::vector<SourceView> views;
    REQUIRE(first->sync(&views));
    Snapshot held;
    REQUIRE(first->take(views.at(0).key, 0, &held));
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(held.host_base);
    // A fork child of the reader holds no lock. It cannot read the session
    // through its copy of the source, and it returns no claims.
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) {
        Snapshot stolen;
        const bool used = first->take(views.at(0).key, 0, &stolen);
        first->unclaim(views.at(0).key);
        first.reset();
        _exit(used ? 1 : 0);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WEXITSTATUS(status) == 0);
    CHECK(load_seqcst(&header->viewer_reading_slot) == held.slot);
    CHECK_FALSE(open_shm_source(test.token, nullptr, &error, nullptr));
    first.reset();
    CHECK(open_shm_source(test.token, nullptr, &error, nullptr));
}

namespace {

SessionState listed_state(const Session& test) {
    std::vector<SessionEntry> entries;
    REQUIRE(list_runs(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    return session_state(entries[0]);
}

}  // namespace

TEST_CASE("live/posix: discovery agrees with Linux reader admission") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* segment = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(segment);
    REQUIRE(publish(segment, 1));
    auto attach = [&] {
        std::string error;
        return open_shm_source(test.token, nullptr, &error, nullptr);
    };
    CHECK(listed_state(test) == SessionState::Running);

    // Two concurrent opens: the lock admits exactly one.
    std::promise<void> start;
    auto go = start.get_future().share();
    auto opener = [&] {
        go.wait();
        return attach();
    };
    auto first = std::async(std::launch::async, opener);
    auto second = std::async(std::launch::async, opener);
    start.set_value();
    auto reader = first.get();
    auto other = second.get();
    REQUIRE(bool(reader) != bool(other));
    if (!reader) reader = std::move(other);
    // Without a heartbeat, and with an expired one, the reader holds the session.
    CHECK(listed_state(test) == SessionState::Viewed);
    MappedControl control(test.token);
    store_release(&control.ctl->viewer_heartbeat_ns, uint64_t{1});
    CHECK(listed_state(test) == SessionState::Viewed);
    CHECK_FALSE(attach());
    reader.reset();
    CHECK(listed_state(test) == SessionState::Running);

    // A reader that exits without a detach leaves its claim. The kernel
    // releases its lock, so discovery offers the session, the next reader is
    // admitted, and its first view sync clears the claim.
    const pid_t lost = fork();
    REQUIRE(lost >= 0);
    if (!lost) {
        auto viewer = attach();
        std::vector<SourceView> views;
        Snapshot held;
        _exit(viewer && viewer->sync(&views) && !views.empty() && viewer->take(views[0].key, 0, &held) ? 0 : 1);
    }
    int status = 0;
    REQUIRE(waitpid(lost, &status, 0) == lost);
    REQUIRE((WIFEXITED(status) && WEXITSTATUS(status) == 0));
    CHECK(info(segment).viewer_reading_slot != CALIPER_LIVE_SLOT_NONE);
    CHECK(listed_state(test) == SessionState::Running);
    reader = attach();
    REQUIRE(reader);
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    CHECK(info(segment).viewer_reading_slot == CALIPER_LIVE_SLOT_NONE);
}

TEST_CASE("live/posix: CUDA admission requires the producer record and preserves CPU series") {
    Session test;
    Producer child(test);
    child.expect_reply();
    std::string error;
    const auto path = published_record(test);
    SessionFile record;
    REQUIRE(read_session_file(path, &record));
    const auto wrong = test.root + "/wrong.json";
    CHECK_FALSE(open_stream_source(test.token, wrong, &error));
    CHECK(error.find("session file") != std::string::npos);
    ++record.start_unix_ms;
    REQUIRE(write_session_file(wrong, record, &error));
    CHECK_FALSE(open_stream_source(test.token, wrong, &error));
    CHECK(error.find("does not identify") != std::string::npos);
    --record.start_unix_ms;
    ++record.shm_dir_ino;
    REQUIRE(write_session_file(wrong, record, &error));
    CHECK_FALSE(open_stream_source(test.token, wrong, &error));
    CHECK(error.find("does not identify") != std::string::npos);
    --record.shm_dir_ino;
    {
        // The test compares stored values. A producer PID that has no process
        // here, as in another PID namespace, does not refuse the source.
        MappedControl control(test.token);
        const int32_t hidden = absent_pid();
        control.ctl->client_pid = hidden;
        record.pid = hidden;
        REQUIRE(write_session_file(wrong, record, &error));
        CHECK(open_stream_source(test.token, wrong, &error));
        control.ctl->client_pid = child.pid;
    }

    auto reader = open_stream_source(test.token, path, &error);
    REQUIRE_MESSAGE(reader, error);
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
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


TEST_CASE("live/posix: cleanup leaves an object that the dead producer did not link") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    // The producer died after a collision on its first view name: the row has
    // the name under an odd generation, and the object belongs to another.
    const auto other = seg_name(test.token, 1);
    const auto other_path = "/dev/shm" + other;
    bool pending = true;
    SUBCASE("an empty object") {
        REQUIRE(shm_unlink(other.c_str()) == 0);
        const int fd = shm_open(other.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
        REQUIRE(fd >= 0);
        close(fd);
    }
    SUBCASE("a symbolic link") {
        REQUIRE(shm_unlink(other.c_str()) == 0);
        REQUIRE(symlink("/dev/null", other_path.c_str()) == 0);
    }
    SUBCASE("a FIFO without a writer") {
        REQUIRE(shm_unlink(other.c_str()) == 0);
        REQUIRE(mkfifo(other_path.c_str(), 0600) == 0);
    }
    SUBCASE("a view with a layout that a reader refuses") {
        // The table names this object as an active view of the dead producer.
        pending = false;
        const int fd = shm_open(other.c_str(), O_RDWR, 0);
        REQUIRE(fd >= 0);
        void* p = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        REQUIRE(p != MAP_FAILED);
        auto* h = static_cast<CaliperLiveSegmentHeader*>(p);
        h->stats_offset[0] = h->slot_offset[0];
        munmap(p, sizeof(CaliperLiveSegmentHeader));
    }
    if (pending) {
        MappedControl control(test.token);
        control.ctl->generation |= 1;
        control.ctl->views[0].state = CALIPER_LIVE_ENTRY_FREE;
    }
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
    struct stat st{};
    CHECK(lstat(other_path.c_str(), &st) == 0);
    CHECK(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(unlink(other_path.c_str()) == 0);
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
    LockFd::window() = nullptr;   // one fork for one interval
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
        if (at_open) LockFd::window() = fork_in_window;
        LockFd lock(opener);
        REQUIRE(lock.get() >= 0);
        REQUIRE(flock(lock.get(), LOCK_EX | LOCK_NB) == 0);
        if (!at_open) LockFd::window() = fork_in_window;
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
    SUBCASE("a fork inside the open interval") { fork_in_lock_window(dir, path, true); }
    SUBCASE("a fork inside the close interval") { fork_in_lock_window(dir, path, false); }
    if (geteuid() != 0) {
        // Write and search permission let the owner replace a known file.
        REQUIRE(chmod(dir.c_str(), S_IWUSR | S_IXUSR) == 0);
        auto client = open_client(test.root.c_str(), test.token.c_str());
        CHECK_MESSAGE(client, caliper_live_last_error());
        auto d = points(2);
        if (client) CHECK(caliper_live_client_add_view(client.get(), &d));
        client.reset();
        REQUIRE(chmod(dir.c_str(), S_IRWXU) == 0);
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    }
}

TEST_CASE("live/posix: a dead session of the token goes before the new control reserves pages") {
    Session test;
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (!pid) {
        CaliperLiveClientDesc desc{};
        desc.struct_size = sizeof desc;
        desc.session = test.token.c_str();
        desc.flags = CALIPER_LIVE_CLIENT_NO_SESSION_FILE;
        auto* client = caliper_live_client_open(&desc);
        auto d = points(2);
        if (client && caliper_live_client_add_view(client, &d)) raise(SIGKILL);
        _exit(1);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    REQUIRE(WIFSIGNALED(status));
    REQUIRE(shm_exists(ctl_name(test.token)));
    REQUIRE(shm_exists(seg_name(test.token, 1)));
    // The volume refuses the new control. The dead session has no record, so
    // this open is the only route that can release its pages.
    fail_reservation = true;
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(std::string(caliper_live_last_error()).find(std::strerror(ENOSPC)) != std::string::npos);
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    CHECK(open_client(test.root.c_str(), test.token.c_str()));
}

TEST_CASE("live/posix: a reader of a dead session does not map a view of the next producer") {
    Session test;
    Producer child(test);
    child.expect_reply();
    auto old_reader = open_reader(test, nullptr);
    const int32_t old_pid = child.pid;
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    auto next = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(next);
    auto d = points(2);
    auto* view = caliper_live_client_add_view(next.get(), &d);
    REQUIRE(view);
    REQUIRE(info(view).segment_name == seg_name(test.token, 1));
    // The next producer can have the PID of the first in another PID namespace.
    auto* h = static_cast<CaliperLiveSegmentHeader*>(info(view).host_ptr);
    h->writer_pid = old_pid;
    store_seqcst(&h->viewer_reading_slot, 1u);
    std::vector<SourceView> views;
    old_reader->sync(&views);
    CHECK(views.empty());
    CHECK(load_seqcst(&h->viewer_reading_slot) == 1u);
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
    CHECK_FALSE(shm_exists(ctl_name(test.token)));

    // An object with a length and holes has no page backing for the claims.
    const std::string control_name = ctl_name(test.token);
    const int fd = shm_open(control_name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    REQUIRE(fd >= 0);
    const int sized = ftruncate(fd, (off_t)ctl_bytes());
    close(fd);
    std::string error;
    const auto sparse = open_shm_source(test.token, nullptr, &error, nullptr);
    shm_unlink(control_name.c_str());
    REQUIRE(sized == 0);
    CHECK_FALSE(sparse);
    CHECK(error.find("backing") != std::string::npos);

    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    fail_reservation = true;
    CHECK(caliper_live_client_add_view(client.get(), &d) == nullptr);
    CHECK(std::string(caliper_live_last_error()).find(std::strerror(ENOSPC)) != std::string::npos);
    CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
    auto reader = open_reader(test, nullptr);
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    CHECK(views.empty());
    REQUIRE(caliper_live_client_add_view(client.get(), &d));
    REQUIRE(reader->sync(&views));
    CHECK(views.size() == 1);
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
                                  int version, int pid, LockFd* owner = nullptr, mode_t mode = 0600,
                                  uint64_t net_ns = 0, const char* boot = nullptr) {
        const std::string path = dir + "/" + file;
        LockFd unused;
        LockFd& fd = owner ? *owner : unused;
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

    LockFd first_owner, second_owner, replacement_owner;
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
    LockFd split_owner;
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
    CHECK(entries[0].alive);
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
