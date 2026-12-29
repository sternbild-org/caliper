// The list of caliper.serve() streams, with records in the form of this host.
#include "live_fixture.h"

#include "compute/live/live_stream_discovery.h"
#include "support/stream_file.h"

using namespace live_test;

namespace {

// One stream record in the folder of the streams, with its producer.
struct Record {
    Record(const Session& test, const std::string& session, int32_t pid, uint64_t start_unix_ms, bool control,
           const std::string& address = "ws://127.0.0.1:54321/v3/stream?token=fixture")
        : path(streams_dir(test.root) + "/" + session + ".json") {
        char host[256] = {};
        REQUIRE(gethostname(host, sizeof host - 1) == 0);
        using caliper_net::Json;
        Json record = Json::object();
        record.set("pid", Json((int64_t)pid));
        record.set("host", Json(std::string(host)));
        record.set("session", Json(session));
        record.set("script", Json("train.py"));
        record.set("start_unix_ms", Json(start_unix_ms));
        record.set("port", Json((int64_t)54321));
        record.set("stream_url", Json(address));
        record.set("control", Json(control));
        owner.open([&] { return open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); });
        REQUIRE((bool)owner);
        REQUIRE(caliper_test::own_stream_file(owner.get(), record));
        const std::string text = record.dump();
        REQUIRE(write(owner.get(), text.data(), text.size()) == (ssize_t)text.size());
    }
    std::string path;
    ProcessFd owner;   // Linux: its lock says that the producer lives
};

std::vector<SessionEntry> streams(const Session& test) {
    std::vector<SessionEntry> entries;
    std::string error;
    REQUIRE_MESSAGE(list_streams(test.root, &entries, &error), error);
    return entries;
}

}  // namespace

TEST_CASE("live/posix: the stream list has the newest stream first and only streams of this host") {
    Session test;
    CHECK(streams(test).empty());   // no folder yet
    REQUIRE(ensure_dir(streams_dir(test.root)));
    const uint64_t now = unix_ms();
    const Record old(test, "old", getpid(), now, false);
    const Record recent(test, "recent", getpid(), now + 1, true);
    const Record elsewhere(test, "elsewhere", getpid(), now, false, "ws://192.0.2.1:54321/v3/stream?token=fixture");
    const auto entries = streams(test);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].session == "recent");
    CHECK(entries[0].control);
    CHECK(entries[0].path == recent.path);
    CHECK(entries[0].script == "train.py");
    CHECK(entries[1].session == "old");
    CHECK_FALSE(entries[1].control);
    CHECK(entries[1].start_unix_ms == now);
    CHECK(std::filesystem::exists(elsewhere.path));   // a record that names another address stays
}

TEST_CASE("live/posix: the stream list removes the record of a dead producer") {
    Session test;
    REQUIRE(ensure_dir(streams_dir(test.root)));
    const pid_t dead = fork();
    REQUIRE(dead >= 0);
    if (!dead) _exit(0);
    REQUIRE(waitpid(dead, nullptr, 0) == dead);
    Record gone(test, "gone", dead, unix_ms(), false);
    gone.owner.close();
    const Record kept(test, "kept", getpid(), unix_ms(), false);
    const auto entries = streams(test);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].session == "kept");
    CHECK_FALSE(std::filesystem::exists(gone.path));
    CHECK(std::filesystem::exists(kept.path));
}
