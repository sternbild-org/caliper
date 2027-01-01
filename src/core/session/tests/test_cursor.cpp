// The session tests of the cursor commands and the cursor events
// (design/instrument-interface.md, Cursor Commands and Cursor Events).
#include <doctest/doctest.h>
#include <limits>

#include <core/session/history.h>
#include <core/session/interactive_commands.h>

#include "core/session/tests/helpers.h"

using namespace caliper_builder;
using namespace session_test;

namespace {

struct Recorder : EventSink {
    std::vector<Event> events;
    std::uint64_t push(Event e) override {
        events.push_back(std::move(e));
        return events.size();
    }
};

TensorData one(float v) {
    TensorResult r = TensorData::allocate(DType::f32, {1});
    REQUIRE(r.error.ok());
    *reinterpret_cast<float*>(r.tensor.mutable_data()) = v;
    return r.tensor;
}

const char* kBlueprint =
    "caliper_blueprint = 4\n"
    "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n";

struct Fixture {
    blueprint::Blueprint blueprint;
    ValueStore values;
    StepHistory history;
    Recorder events;
    Fixture() {
        blueprint::ParseResult r = blueprint::parse_toml(kBlueprint);
        REQUIRE(r.ok());
        blueprint = r.blueprint;
        values.reset(blueprint);
        history.configure(blueprint);
    }
    CommandResult run(const std::string& name, json args, const CursorEncoder& encode = cursor_json) {
        CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = CommandOrigin::agent;
        CommandDescriptor d;
        d.name = name;
        CommandContext ctx{inv, d};
        InstrumentHistory reader(history, {});
        InteractiveContext ic{blueprint, true, values, reader, &events, nullptr, nullptr, {}};
        CommandOutput out = cursor_command(ctx, ic, encode);
        if (out.error) return CommandResult::failure({}, std::move(out.error));
        return CommandResult::success({}, std::move(out.result));
    }
};

}  // namespace

TEST_CASE("the cursor commands refuse a move with no kept steps") {
    Fixture f;
    CHECK(f.run("cursor.get", json::object()).ok);
    CHECK(f.run("cursor.set", {{"step", 3}}).error.code == "cursor.no_history");
    CHECK(f.run("cursor.step", {{"count", -1}}).error.code == "cursor.no_history");
    CHECK(f.run("cursor.step", {{"count", 0}}).error.code == "command.invalid_args");
    CHECK(f.run("cursor.set", {{"live", true}}).ok);
    CHECK(f.events.events.empty());
}

TEST_CASE("cursor.get gives the cursor and each source's kept steps") {
    Fixture f;
    for (int step : {5, 6, 7}) f.history.append("live:act", step, one(float(step)));
    const CommandResult r = f.run("cursor.get", json::object());
    REQUIRE(r.ok);
    CHECK(r.result()["cursor"]["step"] == 7);
    CHECK(r.result()["cursor"]["live"] == true);
    CHECK(r.result()["cursor"]["first"] == 5);
    REQUIRE(r.result()["sources"].size() == 1);
    CHECK(r.result()["sources"][0] == json{{"id", "act"}, {"first", 5}, {"last", 7}, {"steps", 3},
                                         {"requested", 64}, {"bytes", 12}, {"note", nullptr}});
}

TEST_CASE("cursor.get keeps the source range when the receiver evicts the cursor step during encoding") {
    Fixture f;
    f.blueprint.sources.front().history = 1;
    f.history.configure(f.blueprint);
    f.history.append_view("live:act", 10, one(10));
    const auto reply = f.run("cursor.get", json::object(), [&](const CursorState& cursor) {
        // The cursor read precedes the write. Only the retained view still has step 10.
        f.history.append_view("live:act", 20, one(20));
        return cursor_json(cursor);
    });
    REQUIRE(reply.ok);
    CHECK(reply.result()["cursor"]["latest"] == 10);
    REQUIRE(reply.result()["sources"].size() == 1);
    CHECK(reply.result()["sources"][0]["first"] == 10);
    CHECK(reply.result()["sources"][0]["last"] == 10);

    const auto next = f.run("cursor.get", json::object());
    REQUIRE(next.ok);
    CHECK(next.result()["cursor"]["latest"] == 20);
    REQUIRE(next.result()["sources"].size() == 1);
    CHECK(next.result()["sources"][0]["first"] == 20);
    CHECK(next.result()["sources"][0]["last"] == 20);
}

TEST_CASE("cursor.set and cursor.step move the cursor and add one cursor event each") {
    Fixture f;
    for (int step : {10, 20, 30}) f.history.append("live:act", step, one(float(step)));
    CommandResult r = f.run("cursor.set", {{"step", 18}});
    REQUIRE(r.ok);
    CHECK(r.result()["cursor"]["step"] == 20);   // the nearest kept step
    CHECK(r.result()["cursor"]["live"] == false);
    r = f.run("cursor.step", {{"count", -1}});
    CHECK(r.result()["cursor"]["step"] == 10);
    r = f.run("cursor.set", {{"playing", true}, {"speed", 2.5}});
    CHECK(r.result()["cursor"]["playing"] == true);
    CHECK(r.result()["cursor"]["speed"] == 2.5);
    r = f.run("cursor.set", {{"playing", false}});
    r = f.run("cursor.set", {{"live", true}});
    CHECK(r.result()["cursor"]["step"] == 30);
    CHECK(r.result()["cursor"]["live"] == true);
    CHECK(f.run("cursor.set", {{"speed", 5000}}).error.code == "command.invalid_args");

    std::vector<std::string> changes;
    for (const Event& e : f.events.events) {
        CHECK(e.kind == EventKind::cursor);
        CHECK(e.origin == "agent");
        for (const char* key : {"change", "step", "first", "latest", "playing", "speed"}) CHECK(e.fields.contains(key));
        changes.push_back(e.fields["change"]);
    }
    CHECK(changes == std::vector<std::string>{"moved", "moved", "playing", "held", "live"});
    CHECK(f.events.events[0].fields["step"] == 20);
    // The value store follows the cursor for references to the state cursor.
    blueprint::Reference ref;
    ref.kind = blueprint::Reference::Kind::state;
    ref.target = "cursor";
    ref.field = "live";
    (void)f.values.value(ref);
}

TEST_CASE("the cursor commands pass the table's schemas through the session") {
    const std::string ws = fresh_dir("cursor-commands");
    auto s = open_session(ws);
    ok(*s, "blueprint.new");
    ok(*s, "blueprint.set_text", {{"text", std::string(kBlueprint)}});
    for (int step : {1, 2, 3, 4}) s->history().append("live:act", step, one(float(step)));
    json got = ok(*s, "cursor.get");
    CHECK(got["cursor"]["latest"] == 4);
    CHECK(got["sources"].size() == 1);
    got = ok(*s, "cursor.step", {{"count", -2}});
    CHECK(got["cursor"]["step"] == 2);
    got = ok(*s, "cursor.set", {{"live", true}});
    CHECK(got["cursor"]["step"] == 4);
    // Each command added its event to the session's ring.
    const EventRead read = s->events().read(0, EventFilter{{EventKind::cursor}, {}}, 16);
    CHECK(read.events.size() == 2);
}

TEST_CASE("cursor playback advances one step per tick past the precision of a double") {
    // Caliper Net permits signed 64-bit stamps beyond consecutive integers in a double.
    constexpr auto first = std::int64_t{1} << std::numeric_limits<double>::digits;
    constexpr auto last = first + 4;
    Fixture f;
    for (auto step = first; step <= last; ++step) f.history.append("live:act", step, one(1));
    REQUIRE(f.run("cursor.set", {{"step", first}, {"playing", true}, {"speed", 1}}).ok);
    REQUIRE(f.history.cursor().step == first);

    for (auto expected = first + 1; expected <= last; ++expected) {
        f.history.tick(1.0);
        const CursorState cursor = f.history.cursor();
        CHECK(cursor.step == expected);
        CHECK(cursor.playing == (expected < last));
        CHECK(cursor.live == (expected == last));
    }
}

TEST_CASE("forward cursor steps stop at the last kept step for the largest signed count") {
    Fixture f;
    for (int step : {10, 20}) f.history.append("live:act", step, one(1));
    constexpr auto count = std::numeric_limits<std::int64_t>::max();

    // The cursor.step schema in registry/commands.toml permits at most 1,000 steps in either direction.
    REQUIRE(f.run("cursor.step", {{"count", 1000}}).ok);
    CHECK(f.run("cursor.step", {{"count", 1001}}).error.code == "command.invalid_args");
    CHECK(f.run("cursor.step", {{"count", count}}).error.code == "command.invalid_args");
    REQUIRE(f.run("cursor.step", {{"count", -1000}}).ok);
    REQUIRE(f.history.cursor().step == 10);

    // The first call starts at 10, and the second call starts at the last kept step.
    REQUIRE(f.history.step_cursor(count).step == 20);
    CHECK(f.history.step_cursor(count).step == 20);
}

TEST_CASE("whole decimal steps and counts move the cursor to the same kept steps as integers") {
    auto s = open_session(fresh_dir("cursor-whole-steps"));
    ok(*s, "blueprint.new");
    ok(*s, "blueprint.set_text", {{"text", kBlueprint}});
    for (int step : {1, 2, 3}) s->history().append("live:act", step, one(float(step)));
    for (const json& step : {json(2), json(2.0)}) {
        ok(*s, "cursor.set", {{"live", true}});
        CHECK(ok(*s, "cursor.set", {{"step", step}})["cursor"]["step"] == 2);
        CHECK(ok(*s, "cursor.step", {{"count", step.is_number_float() ? json(-1.0) : json(-1)}})["cursor"]["step"] == 1);
    }
}
