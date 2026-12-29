// The live session protocol through the real client and reader, without an app.
#define DOCTEST_CONFIG_IMPLEMENT
#include "live_fixture.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CALIPER_TEST_SANITIZER
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CALIPER_TEST_SANITIZER
#endif
#endif
#ifdef CALIPER_TEST_SANITIZER
#include <sanitizer/common_interface_defs.h>
#endif

using namespace live_test;

namespace {

bool heartbeat_arrived(const Client& client) {
    int32_t viewer = 0;
    uint64_t age = UINT64_MAX;   // no heartbeat
    return caliper_live_client_viewer(client.get(), &viewer, &age) == 1 && viewer == getppid() && age != UINT64_MAX;
}

int producer(const char* root, const char* token) {
    if (!prepare_producer()) return 1;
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
            const pid_t worker = fork_producer(command, [&] {
                // Keep the inherited descriptors open until the test releases us.
                if (!transfer(STDOUT_FILENO, &reply, true)) return;
                transfer(STDIN_FILENO, &command, false);
                if (kForkKeepsDevice) client.reset();
                transfer(STDOUT_FILENO, &reply, true);   // a crash in the close gives no reply
            });
            if (worker < 0) return 1;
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
        // The heartbeat of the reader came here. The attached state would also need it to be younger than one window.
        if (command == 'p' && (!heartbeat_arrived(client) || !publish(view, 22))) return 1;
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

// A viewer that reads one frame and then makes no heartbeat. Each command asks
// whether the frame still has the bytes that the viewer took.
int stalled_viewer(const char* root, const char* token) {
    std::shared_ptr<void> device;
    reader_device(device);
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

// The control segment of a session, which a viewer receives. The viewer goes before the return.
std::shared_ptr<void> map_control(const Session& test) {
    std::string error;
    auto connection = caliper_test::connect(test.root, test.token, &error);
    REQUIRE_MESSAGE(connection, error);
    void* p = mmap(nullptr, ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, connection->control(), 0);
    REQUIRE(p != MAP_FAILED);
    return {p, [](void* at) { munmap(at, ctl_bytes()); }};
}

}  // namespace

TEST_CASE("live/posix: discovery, snapshots and claims across processes") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    const auto* replaced = replaced_view(reader, next);
    REQUIRE(replaced);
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
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    siginfo_t ended{};
    REQUIRE(waitid(P_PID, child.pid, &ended, WEXITED | WNOWAIT) == 0);
    CHECK_FALSE(reader->producer_alive());   // before its parent asks for the exit status
    const int status = child.finish();
    REQUIRE(status >= 0);
    CHECK(WIFSIGNALED(status));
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
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    CaliperLiveSessionInfo entry{};
    entry.struct_size = sizeof entry;
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &entry, 1) == 1);
    CHECK(entry.path == files.record);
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

TEST_CASE("live/posix: a temporary file that does not open gives its path and the system error") {
    Session test;
    REQUIRE(ensure_dir(sessions_dir(test.root)));
    // A folder with the name of the temporary file stays, because unlink() removes no folder.
    for (const std::string& path : {files_of(test).token, files_of(test).record}) {
        const std::string blocked = path + kNewSuffix;
        REQUIRE(mkdir(blocked.c_str(), 0700) == 0);
        CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
        CHECK(std::string(caliper_live_last_error()) ==
              "live_client_open: open('" + blocked + "'): " + std::strerror(EEXIST));
        REQUIRE(rmdir(blocked.c_str()) == 0);
    }
}

TEST_CASE("live/posix: malformed ranges are rejected before a claim") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    CHECK(error.find("no run '" + test.token + "'") != std::string::npos);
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
    std::vector<std::string> paths;
    const auto record = [&](int32_t pid, const char* lock) {
        paths.clear();
        for (const auto& name : version_2_records(pid, test.token)) {
            paths.push_back(dir + "/" + name);
            std::ofstream(paths.back()) << "{\n  \"protocol\": 2,\n  \"pid\": " << pid
                << ",\n  \"proc_start_us\": " << proc_start_us(pid) << ",\n  \"record_lock\": " << lock
                << ",\n  \"session\": \"" << test.token << "\",\n  \"script\": \"old.py\",\n  \"start_unix_ms\": 1,\n"
                << "  \"views\": [\"loss\"],\n  \"segments\": [\"/" << test.token << "-ctl\"]\n}\n";
        }
        return paths;
    };
    const auto dead = record(INT32_MAX, "1");
    const auto running = record((int32_t)getpid(), "true");
    std::vector<std::unique_ptr<ProcessFd>> owners;   // Linux: the proof that the producer runs
    for (const auto& path : running) {
        owners.push_back(std::make_unique<ProcessFd>([&] { return open(path.c_str(), O_WRONLY | O_CLOEXEC); }));
        REQUIRE(flock(owners.back()->get(), LOCK_EX | LOCK_NB) == 0);
    }

    std::vector<SessionEntry> entries;
    REQUIRE(list_runs(test.root, &entries, nullptr));
    REQUIRE(entries.size() == running.size());
    for (const auto& entry : entries) {
        CHECK(std::count(running.begin(), running.end(), entry.path) == 1);
        CHECK(entry.script == "old.py");
        CHECK(session_state(entry) == SessionState::Incompatible);
        CHECK_FALSE(can_attach(entry));
    }
    for (const auto& path : dead) CHECK(std::filesystem::exists(path));
}

TEST_CASE("live/posix: a fork child of a viewer has no part in the session") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the reader");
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

// The runtime of a sanitizer opens its report file at its first message. Without a descriptor for the
// file, it ends the process and the message is lost. Thus the file is open before the process uses its
// descriptors. A file without a message goes when the descriptors are free again.
void open_sanitizer_report() {
#ifdef CALIPER_TEST_SANITIZER
    __sanitizer_get_report_path();
#endif
}
void close_empty_sanitizer_report() {
#ifdef CALIPER_TEST_SANITIZER
    const char* file = __sanitizer_get_report_path();
    struct stat st{};
    if (!file || stat(file, &st) != 0 || st.st_size != 0) return;   // no file, or a file with a message
    const std::string path = file;
    __sanitizer_set_report_path(path.substr(0, path.rfind('.')).c_str());   // the runtime adds the process ID
    unlink(path.c_str());
#endif
}

// Uses each free descriptor of this process, except `spare` of them.
std::vector<int> use_descriptors(size_t spare) {
    open_sanitizer_report();
    std::vector<int> used;
    for (int fd; (fd = dup(STDIN_FILENO)) >= 0;) used.push_back(fd);
    for (; spare && !used.empty(); --spare) { close(used.back()); used.pop_back(); }
    return used;
}
void release(std::vector<int>& used) {
    for (const int fd : used) close(fd);
    used.clear();
    close_empty_sanitizer_report();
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
    int arrived = 0;
    std::string reason;
    const std::function<void(uint64_t, int, const std::string&)> take =
        [&](uint64_t, int file, const std::string& why) { if (file < 0) reason = why; else ++arrived; };
    auto ask = [&] {
        connection->request(1);
        while (connection->open_requests() && !connection->ended()) {
            caliper_test::wait_for_producer(connection->descriptor());
            connection->receive(take);
        }
    };
    // UndefinedBehaviorSanitizer makes a pipe for its first check of each virtual table. Without a descriptor,
    // it reports a valid object as invalid or ends the process. With libc++, the call of `take` has this check.
    // Thus the first view arrives before the limit.
    ask();
    used = use_descriptors(0);
    ask();
    release(used);
    char reply = arrived == 1 && names_limit(reason) && !connection->ended() ? '!' : '?';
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
    if (auto result = extra_command(argc, argv)) return *result;
    caliper_test::test_program = argv[0];
    doctest::Context context(argc, argv);
    const int result = context.run();
    return context.shouldExit() ? result : caliper_test::finish(result);
}
