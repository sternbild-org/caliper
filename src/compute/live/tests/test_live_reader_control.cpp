// The session of a viewer without a source: its identity, its heartbeat and the copy of the table.
#include "live_fixture.h"

#include "compute/live/live_reader_control.h"
#include "compute/live/shared_source.h"

using namespace live_test;

namespace {

std::unique_ptr<SessionConnection> admitted_viewer(const Session& test) {
    std::string error;
    auto connection = caliper_test::connect(test.root, test.token, &error);
    REQUIRE_MESSAGE(connection, error);
    return connection;
}

}  // namespace

TEST_CASE("live/posix: the reader control names its session, writes the heartbeat and sees the close") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE_MESSAGE(client, std::string(caliper_live_last_error()));
    std::string error;
    auto connection = admitted_viewer(test);
    auto memory = map_control(*connection, &error);
    REQUIRE_MESSAGE(memory, error);
    const auto* words = static_cast<const CaliperLiveControl*>(memory.get());
    std::shared_ptr<Admission> admission;
    {
        ReaderControl control(std::move(connection), memory, nullptr);
        CHECK(control.session() == test.token);
        CHECK(control.producer_pid() == getpid());
        CHECK(control.start_unix_ms() == words->start_unix_ms);
        CHECK_FALSE(control.stream_reads());
        REQUIRE(control.admitted());
        control.heartbeat();
        CHECK(load_acquire(&words->viewer_heartbeat_ns) != 0);
        control.detach();
        CHECK(load_acquire(&words->viewer_heartbeat_ns) == 0);
        CHECK_FALSE(control.closed());

        client.reset();
        caliper_test::wait_for_producer(control.connection().descriptor());
        control.connection().receive([](uint64_t, int, const std::string&) {});
        CHECK(control.ended());
        CHECK(control.closed());
        admission = control.admission();
    }
    CHECK(admission->held());   // a pending read keeps the connection after its source
}

TEST_CASE("live/posix: the reader control copies each complete table one time") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE_MESSAGE(client, std::string(caliper_live_last_error()));
    auto words = std::make_shared<CaliperLiveControl>();   // the test writes this control itself
    ReaderControl control(admitted_viewer(test), words, nullptr);
    uint64_t seen = UINT64_MAX;
    std::vector<StreamEntry> table;
    words->views[1].kind = CALIPER_LIVE_KIND_SERIES;
    REQUIRE(control.read_table(&seen, &table));
    CHECK(seen == 0);
    REQUIRE(table.size() == std::size(words->views));
    CHECK(table[1].kind == CALIPER_LIVE_KIND_SERIES);
    CHECK_FALSE(control.read_table(&seen, &table));
    words->generation = 1;   // the producer changes the table
    words->views[1].kind = CALIPER_LIVE_KIND_POINTS;
    CHECK_FALSE(control.read_table(&seen, &table));
    CHECK(seen == 0);
    CHECK(table[1].kind == CALIPER_LIVE_KIND_SERIES);
    words->generation = 2;
    CHECK(control.read_table(&seen, &table));
    CHECK(seen == 2);
    CHECK(table[1].kind == CALIPER_LIVE_KIND_POINTS);
}
