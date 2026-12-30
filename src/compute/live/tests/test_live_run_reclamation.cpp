// The cleanup of dead sessions, without a session list.
#include "live_fixture.h"

#include "compute/live/live_run_reclamation.h"

using namespace live_test;

TEST_CASE("live/posix: the cleanup leaves the files of a session with an owner") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE_MESSAGE(client, std::string(caliper_live_last_error()));
    const auto before = session_files(test);
    CHECK(before.size() == 3);
    clean_session(files_of(test));
    CHECK(session_files(test).size() == before.size());
    CHECK(lock_state(files_of(test).token) == LockState::Held);
}

TEST_CASE("live/posix: the cleanup needs the folder lock and removes each file of a dead session") {
    Session test;
    REQUIRE(ensure_dir(sessions_dir(test.root)));
    const auto files = files_of(test);
    const std::string unfinished = files.token + kNewSuffix;
    for (const auto& path : {files.token, files.record, files.record + kNewSuffix, unfinished}) std::ofstream{path};
    REQUIRE(lock_state(files.token) == LockState::Free);
    {
        const SessionDirectoryLock other(files.token);
        REQUIRE((bool)other);
        clean_session(files);
        clean_new_token(unfinished);
        CHECK(session_files(test).size() == 4);
    }
    clean_new_token(unfinished);
    CHECK_FALSE(std::filesystem::exists(unfinished));
    CHECK(session_files(test).size() == 3);
    clean_session(files);
    CHECK(session_files(test).empty());
}
