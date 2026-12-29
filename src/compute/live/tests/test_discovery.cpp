// The list of the local sessions: its errors, its texts for each thread and the state of a row.
#include "live_fixture.h"

using namespace live_test;

TEST_CASE("live/posix: a failed scan gives an empty list and its reason") {
    Session test;
    const std::string dir = sessions_dir(test.root);
    std::ofstream{dir};   // a file in the place of the folder
    std::vector<SessionEntry> entries(1);
    std::string error;
    CHECK_FALSE(list_runs(test.root, &entries, &error));
    CHECK(entries.empty());
    CHECK(error.find("opendir('" + dir + "')") == 0);
    CHECK(listed(test) == -1);
    CHECK(caliper_live_last_error() == "live_list_sessions: " + error);

    REQUIRE(unlink(dir.c_str()) == 0);
    CHECK(listed(test) == 0);
    CHECK(std::string(caliper_live_last_error()).empty());
}

TEST_CASE("live/posix: each thread has its own data root text and its own error") {
    CHECK(caliper_live_list_sessions(nullptr, -1) == -1);
    CHECK(std::string(caliper_live_last_error()) == "live_list_sessions: null out with cap > 0");
    const char* here = caliper_live_data_root();
    const std::string root = here;
    std::thread([&] {
        CHECK(std::string(caliper_live_last_error()).empty());
        const char* there = caliper_live_data_root();
        CHECK(there != here);
        CHECK(there == root);
    }).join();
    CHECK_FALSE(std::string(caliper_live_last_error()).empty());
    CHECK(here == root);
}

TEST_CASE("live/posix: a viewer can take a session of this protocol without a viewer, and each stream") {
    SessionEntry entry;
    entry.protocol = (int32_t)CALIPER_LIVE_PROTOCOL_VERSION;
    CHECK(session_state(entry) == SessionState::Running);
    CHECK(can_attach(entry));
    entry.viewer_pid = 7;
    CHECK(session_state(entry) == SessionState::Viewed);
    entry.viewer_pid = 0;
    entry.viewed = true;
    CHECK_FALSE(can_attach(entry));
    entry.protocol = 2;
    CHECK(session_state(entry) == SessionState::Incompatible);
    entry.stream_url = "ws://127.0.0.1:1/v3/stream?token=fixture";
    CHECK(session_state(entry) == SessionState::Running);
}
