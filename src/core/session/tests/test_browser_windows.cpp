// The windows of the browser session (page.snapshot with `window`). Each window shows its own instrument, and
// one publication holds a whole page for each shown instrument. A window ends with its held request, with
// another choice or with its browser session, and never after a time.
#include <doctest/doctest.h>

#include <memory>
#include <set>
#include <string>

#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/run_control.h>
#include <core/session/session.h>

#include "core/session/tests/helpers.h"
#include "protocol/caliper_codes.gen.h"

using namespace caliper_builder;
using namespace session_test;

namespace {

std::string instrument(const std::string& title, const std::string& source, double level) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"" + title + "\"\n[[source]]\nid = \"data\"\ncatalog = \"" +
           source + "\"\n[[state]]\nid = \"level\"\ntype = \"number\"\ndefault = " + std::to_string(level) +
           "\nmin = 0.0\nmax = 1.0\n" + panel_text("chart", "series", "y = \"data\"");
}

// Two instruments with the same input and panel IDs. Only the start values differ.
std::string inputs(const std::string& title, double level) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"" + title + "\"\n[[state]]\nid = \"level\"\ntype = \"number\"\n"
           "default = " + std::to_string(level) + "\nmin = 0.0\nmax = 1.0\n[[control]]\nid = \"gain\"\nkind = \"slider\"\n"
           "bind = \"value\"\noptions = { min = 0, max = 10, value = 2 }\n" +
           panel_text("world", "scene", "scene = \"live:model\"");
}

// A run that keeps the arguments of each evaluation.
struct EvalRun final : RunControl {
    std::vector<json> asked;
    RunState state() override {
        RunState run;
        run.attached = run.control = true;
        return run;
    }
    Error set_param(const std::string&, const json&) override { return {}; }
    Error run_action(const std::string&) override { return {}; }
    Error pause(RunPauseOp, std::int64_t) override { return {}; }
    CommandOutput interpret(const std::string&, const json& params, std::uint32_t) override {
        asked.push_back(params);
        return CommandOutput::ok({{"request_id", 1}, {"pending", true}, {"result", nullptr}});
    }
};

TensorData one_value(float value) {
    std::vector<std::uint8_t> bytes(sizeof value);
    std::memcpy(bytes.data(), &value, sizeof value);
    TensorResult r = TensorData::from_bytes(DType::f32, {1}, std::move(bytes));
    REQUIRE(r.error.ok());
    return r.tensor;
}

struct LiveValues final : CatalogDataSource {
    std::uint64_t generation(const std::string&) override { return 1; }
    ServedData read(const std::string& id, const ServedRequest&) override {
        ServedData out;
        out.generation = 1;
        out.tensor = one_value(id == "live:loss" ? 1.0f : 3.0f);
        return out;
    }
};

struct Browser {
    std::unique_ptr<Session> s;
    explicit Browser(const std::string& name) : s(open_session(fresh_dir(name))) {
        save("loss", instrument("Loss", "live:loss", 0.25));
        save("scores", instrument("Scores", "live:scores", 0.5));
        s->history().append_view("live:loss", 1, one_value(1));
        s->history().append_view("live:scores", 2, one_value(2));
        s->history().append_view("live:scores", 3, one_value(3));
    }
    void save(const std::string& id, const std::string& text) {
        ok(*s, "blueprint.new");
        ok(*s, "blueprint.set_text", {{"text", text}});
        ok(*s, "instrument.save", {{"id", id}});
    }
    void open(const std::string& id) { ok(*s, "instrument.open", {{"id", id}}); }
    CommandResult request(json args, CommandOrigin origin = CommandOrigin::ui, const std::string& connection = "one") {
        CommandInvocation inv;
        inv.name = "page.snapshot";
        inv.args = std::move(args);
        inv.origin = origin;
        inv.client = "browser";
        inv.connection = connection;
        return s->invoke(std::move(inv));
    }
    PageSnapshot read(json args, CommandOrigin origin = CommandOrigin::ui, const std::string& connection = "one") {
        const CommandResult result = request(std::move(args), origin, connection);
        REQUIRE_MESSAGE(result.ok, result.error.message);
        PageSnapshotDecode d = page_snapshot_from_json(json::parse(command_result_value(result).dump()));
        REQUIRE_MESSAGE(d.ok(), d.why);
        return std::move(d.snapshot);
    }
    // The request that a page holds after `at`. It has no answer yet.
    CommandResult hold(const std::string& window, const std::string& instrument, const PageSnapshot& at) {
        json args = {{"window", window}, {"follow", true}, {"known_frame", at.frame_version},
                     {"known_blueprint", at.blueprint_version}};
        if (!instrument.empty()) args["instrument"] = instrument;
        CommandResult held = request(args);
        REQUIRE(held.ok);
        REQUIRE(held.deferred);
        Error error;
        REQUIRE_FALSE(held.deferred->try_write(error));
        return held;
    }
    bool shows(const std::string& instrument) { return s->publish_frame()->pages.count(instrument) != 0; }
};

}  // namespace

TEST_CASE("browser window: one publication holds a whole page for each shown instrument") {
    Browser b("browser-window-pages");
    REQUIRE(b.s->publish_frame()->blueprint->instrument == "scores");
    CHECK_FALSE(b.s->has_browser_window());

    const PageSnapshot page = b.read({{"window", "w1"}, {"instrument", "loss"}});
    CHECK(b.s->has_browser_window());
    CHECK(page.displayed);
    CHECK(page.instrument == "loss");
    REQUIRE(page.blueprint_text);
    REQUIRE(page.frame);
    CHECK(page.frame->states.at("level") == 0.25);
    CHECK(page.frame->kept_steps == std::vector<std::int64_t>{1});

    const auto frame = b.s->publish_frame();
    CHECK(frame->page->kept_steps == std::vector<std::int64_t>{2, 3});
    REQUIRE(frame->pages.size() == 1);
    CHECK(frame->page_of("loss").frame->kept_steps == std::vector<std::int64_t>{1});
    CHECK(frame->page_of("").frame == frame->page);
    CHECK(frame->page_of("scores").frame == frame->page);
    CHECK_FALSE(frame->page_of("absent").frame);
    CHECK(b.s->publish_frame() == frame);
}

TEST_CASE("browser window: a held request answers only for a change of its own instrument") {
    Browser b("browser-window-follow");
    const auto app = b.hold("w1", "", b.read({{"window", "w1"}}));
    const auto own = b.hold("w2", "loss", b.read({{"window", "w2"}, {"instrument", "loss"}}));

    ok(*b.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    b.s->publish_frame();
    CHECK(app.deferred->ready());
    CHECK_FALSE(own.deferred->ready());

    b.s->history().append_view("live:loss", 4, one_value(4));
    b.s->publish_frame();
    REQUIRE(own.deferred->ready());
    const json answer = command_result_value(own);
    CHECK(answer["instrument"] == "loss");
    CHECK(answer["frame"]["kept_steps"] == json::parse("[[1, 3, 2]]"));
}

TEST_CASE("browser window: the end of the held request ends the window") {
    Browser b("browser-window-end");
    const PageSnapshot at = b.read({{"window", "w1"}, {"instrument", "loss"}});
    {
        const auto held = b.hold("w1", "loss", at);
        CHECK(b.shows("loss"));
    }
    CHECK_FALSE(b.shows("loss"));
    CHECK_FALSE(b.s->has_browser_window());

    // An answered request leaves the window, because the page sends the next one.
    const PageSnapshot again = b.read({{"window", "w1"}, {"instrument", "loss"}});
    {
        const auto held = b.hold("w1", "loss", again);
        b.s->history().append_view("live:loss", 5, one_value(5));
        b.s->publish_frame();
        CHECK(command_result_value(held)["instrument"] == "loss");
    }
    CHECK(b.shows("loss"));
}

TEST_CASE("browser window: a late end of an old request leaves the new choice") {
    Browser b("browser-window-choice");
    b.save("third", instrument("Third", "live:third", 0.75));
    auto old = std::make_unique<CommandResult>(b.hold("w1", "loss", b.read({{"window", "w1"}, {"instrument", "loss"}})));
    const PageSnapshot next = b.read({{"window", "w1"}, {"instrument", "scores"}});
    CHECK(next.instrument == "scores");
    REQUIRE(next.blueprint_text);
    CHECK_FALSE(b.shows("loss"));
    old.reset();
    CHECK(b.shows("scores"));
}

TEST_CASE("browser window: the end of the browser session ends its windows") {
    Browser b("browser-window-session");
    b.read({{"window", "w1"}, {"instrument", "loss"}}, CommandOrigin::ui, "one");
    b.s->keep_browser_windows("one");
    CHECK(b.shows("loss"));
    b.s->keep_browser_windows("two");
    CHECK_FALSE(b.shows("loss"));
    CHECK_FALSE(b.s->has_browser_window());
}

TEST_CASE("browser window: a viewer link has no window and reads what panel.data reads") {
    Browser b("browser-window-viewer");
    const PageSnapshot saved = b.read({{"window", "w1"}, {"instrument", "loss"}}, CommandOrigin::viewer);
    CHECK_FALSE(b.s->has_browser_window());
    CHECK_FALSE(saved.displayed);
    REQUIRE(saved.frame);
    CHECK(saved.frame->states.empty());
    CHECK(saved.frame->kept_steps.empty());
    CHECK(saved.frame->run.empty());

    // It sees the whole page while a window of the person shows the instrument, as for the app window.
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    const PageSnapshot shown = b.read({{"instrument", "loss"}}, CommandOrigin::viewer);
    CHECK(shown.displayed);
    REQUIRE(shown.frame);
    CHECK(shown.frame->kept_steps == std::vector<std::int64_t>{1});
    const PageSnapshot own = b.read({{"instrument", "loss"}, {"cursor_step", 1}}, CommandOrigin::viewer);
    REQUIRE(own.frame);
    CHECK(own.frame->page_step == 1);
}

TEST_CASE("browser window: a window of the person gets the project and follows it") {
    Browser b("browser-window-tabs");
    const PageSnapshot bare = b.read({{"window", "w1"}, {"instrument", "loss"}});
    CHECK_FALSE(bare.project);   // a session without the app has no bars
    CHECK(bare.tabs_version.empty());

    PageTab loss, scores, broken;
    loss.id = "loss";
    loss.name = "Loss";
    loss.original = true;
    loss.unread = true;
    loss.loss = "2 snapshots lost on Loss";
    scores.id = "scores";
    scores.name = "Scores";
    scores.unsaved = true;
    broken.id = broken.name = "broken";
    broken.refusal = "It does not load.";
    PageProject project{{loss, scores, broken}, "class-separation", "", "Apple M4 Max",
                        {"Mac \xC2\xB7 Metal \xC2\xB7 local", "Apple M4 Max \xC2\xB7 Metal \xC2\xB7 local process", StatusTone::ready}, {}};
    b.s->set_page_project(project);
    const PageSnapshot page = b.read({{"window", "w1"}, {"instrument", "loss"}});
    REQUIRE(page.project);
    CHECK(*page.project == project);
    CHECK_FALSE(page.tabs_version.empty());
    CHECK(page.frame_version == bare.frame_version);   // the list is no part of the frame
    // The same list is no new publication.
    const auto frame = b.s->publish_frame();
    b.s->set_page_project(project);
    CHECK(b.s->publish_frame() == frame);
    CHECK_FALSE(b.read({{"window", "w1"}, {"instrument", "loss"}, {"known_tabs", page.tabs_version}}).project);

    const auto hold = [&](json known, CommandOrigin origin) {
        known.update({{"instrument", "loss"}, {"follow", true}, {"known_frame", page.frame_version},
                      {"known_blueprint", page.blueprint_version}});
        const CommandResult held = b.request(std::move(known), origin);
        REQUIRE(held.deferred);
        Error error;
        CHECK_FALSE(held.deferred->try_write(error));
        return held;
    };
    const auto held = hold({{"window", "w1"}, {"known_tabs", page.tabs_version}}, CommandOrigin::ui);
    const auto plain = hold(json::object(), CommandOrigin::ui);
    const auto viewer = hold({{"known_tabs", "0"}}, CommandOrigin::viewer);
    project.tabs[1].unread = true;
    project.allow_all = "allow all for MCP clients";
    project.agent = {"Agent failed", "", StatusTone::error};
    project.tabs_busy = true;
    project.save = SaveQuestion{"7", "Scores", SaveQuestion::State::saving, true, "The disk is full."};
    project.run = {"mnist.py", {"--steps", "400"}, true};
    project.stop = {"mnist-2", true};
    b.s->set_page_project(project);
    b.s->publish_frame();
    REQUIRE(held.deferred->ready());
    const PageSnapshotDecode next = page_snapshot_from_json(command_result_value(held));
    REQUIRE_MESSAGE(next.ok(), next.why);
    REQUIRE(next.snapshot.project);
    CHECK(*next.snapshot.project == project);
    CHECK(next.snapshot.tabs_version != page.tabs_version);
    CHECK(next.snapshot.frame_version == page.frame_version);
    CHECK_FALSE(next.snapshot.frame);
    CHECK_FALSE(next.snapshot.blueprint_text);
    // A window that states no version waits for its page.
    CHECK_FALSE(plain.deferred->ready());
    // The instruments of the project and the facts beside them are no part of a viewer link.
    CHECK_FALSE(viewer.deferred->ready());
    const json linked = command_result_value(b.request({{"instrument", "loss"}, {"known_tabs", "0"}}, CommandOrigin::viewer));
    CHECK(linked["instrument"] == "loss");
    for (const char* field : {"tabs", "tabs_version", "workspace", "allow_all", "device", "link", "agent", "tabs_busy", "save", "run",
                              "stop", "approvals"})
        CHECK_FALSE(linked.contains(field));

    // The version is of the content, thus an earlier list has its earlier version again.
    project.tabs[1].unread = false;
    project.allow_all.clear();
    project.agent = {};
    project.tabs_busy = false;
    project.save.reset();
    project.stop.stopping = false;
    b.s->set_page_project(project);
    CHECK(b.read({{"window", "w1"}, {"instrument", "loss"}}).project->stop == PageStop{"mnist-2", false});
    project.stop = {};
    CHECK(b.read({{"window", "w1"}, {"instrument", "loss"}}).project->run == project.run);
    project.run = {};
    b.s->set_page_project(project);
    CHECK(b.read({{"window", "w1"}, {"instrument", "loss"}}).tabs_version == page.tabs_version);
}

TEST_CASE("browser window: a window of the person gets the step and the age of its late data") {
    Browser b("browser-window-late");
    EvalRun run;
    b.s->set_run_control(&run);
    const PageSnapshot fresh = b.read({{"window", "w1"}, {"instrument", "loss"}});
    CHECK(fresh.frame->late.empty());

    const auto arrived = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    b.s->set_late_panels({{"loss", {{"chart", {12, arrived}}}}, {"scores", {{"chart", {40, arrived}}}}});
    const PageSnapshot late = b.read({{"window", "w1"}, {"instrument", "loss"}});
    CHECK(late.frame_version != fresh.frame_version);
    REQUIRE(late.frame->late.size() == 1);   // the late panels of its own instrument alone
    CHECK(late.frame->late.at("chart").step == 12);
    CHECK(late.frame->late.at("chart").arrived >= arrived);
    // The age is of the answer. A reader adds the time since the answer.
    const json answer = command_result_value(b.request({{"window", "w1"}, {"instrument", "loss"}}));
    CHECK(answer["frame"]["late"]["chart"]["age_ms"].get<std::int64_t>() >= 5000);
    // Time alone makes no new frame.
    b.s->set_late_panels({{"loss", {{"chart", {12, arrived}}}}});
    CHECK(b.read({{"window", "w1"}, {"instrument", "loss"}}).frame_version == late.frame_version);

    const json linked = command_result_value(b.request({{"instrument", "loss"}}, CommandOrigin::viewer));
    REQUIRE(linked["frame"].is_object());
    CHECK_FALSE(linked["frame"].contains("late"));

    b.s->set_late_panels({});
    CHECK(b.read({{"window", "w1"}, {"instrument", "loss"}}).frame->late.empty());
}

TEST_CASE("browser window: an age ends when the page shows data that arrived after it") {
    Browser b("browser-window-late-newer");
    EvalRun run;
    b.s->set_run_control(&run);
    b.s->data_sources().set(CatalogKind::live, std::make_shared<LiveValues>());
    const json window = {{"window", "w1"}, {"instrument", "loss"}};
    const auto shown = [](const PageSnapshot& page) { return page.frame->panels.at(0)->sources.at(0).step; };
    REQUIRE(shown(b.read(window)) == 1);

    b.s->set_late_panels({{"loss", {{"chart", {1, std::chrono::steady_clock::now()}}}}});
    CHECK(b.read(window).frame->late.at("chart").step == 1);

    // A receiver adds a step before the window finds the ages again.
    b.s->history().append_view("live:loss", 2, one_value(2));
    const PageSnapshot newer = b.read(window);
    REQUIRE(shown(newer) == 2);
    CHECK(newer.frame->late.empty());

    b.s->set_late_panels({{"loss", {{"chart", {2, std::chrono::steady_clock::now()}}}}});
    CHECK(b.read(window).frame->late.at("chart").step == 2);
}

TEST_CASE("page: the person learns whether the app window evaluates for the page") {
    Browser b("browser-app-evaluates");
    b.open("loss");
    const auto page = [&](CommandOrigin origin = CommandOrigin::ui) {
        return command_result_value(b.request(json::object(), origin)).at("frame");
    };
    CHECK_FALSE(page().contains("app_evaluates"));

    // The app window draws the panels of its instrument. A page that waits learns it.
    const PageSnapshot before = b.read(json::object());
    const CommandResult held = b.request({{"follow", true}, {"known_frame", before.frame_version},
                                          {"known_blueprint", before.blueprint_version}});
    REQUIRE(held.deferred);
    Error error;
    CHECK_FALSE(held.deferred->try_write(error));
    b.s->set_app_evaluates(true);
    b.s->publish_frame();
    REQUIRE(held.deferred->ready());
    CHECK(page().at("app_evaluates") == true);
    CHECK(b.read(json::object()).frame->app_evaluates);
    CHECK_FALSE(page(CommandOrigin::viewer).contains("app_evaluates"));
    // The app window evaluates for its own instrument only.
    CHECK_FALSE(b.read({{"window", "w1"}, {"instrument", "scores"}}).frame->app_evaluates);

    b.s->set_app_evaluates(false);   // Home
    b.s->publish_frame();
    CHECK_FALSE(page().contains("app_evaluates"));
}

TEST_CASE("page: the pen input of a page goes to the pad of the app window, and the ink comes back to each window") {
    Browser b("browser-page-ink");
    b.open("loss");
    // The app window shows the pad. The app gives its ink after each draw.
    PageInk ink;
    ink.instrument = "loss";
    ink.panel = "chart";
    ink.pixels.assign(784, 0.0f);
    ink.writable = ink.connected = true;
    const auto draw = [&](float value, std::uint64_t serial, std::set<std::string> open) {
        ink.pixels.front() = value;
        ink.serial = serial;
        ink.open = std::move(open);
        b.s->set_page_ink(ink);
        return b.s->publish_frame();
    };
    const auto send = [&](const std::string& window, int gesture, const std::string& action, json more = json::object()) {
        more.update({{"window", window}, {"panel", "chart"}, {"gesture", gesture}, {"action", action}, {"instrument", "loss"}});
        return invoke(*b.s, "stroke.input", more);
    };
    const auto points = [](std::vector<std::pair<double, double>> list) { return json{{"radius", 1.95}, {"points", list}}; };
    const auto waiting = [&] { return b.s->publish_frame()->stroke_inputs; };

    // Without a pad there is no ink, and the command is refused.
    CHECK(b.read({{"window", "w1"}}).ink_version.empty());
    CHECK(send("w1", 1, "ink", points({{1, 2}})).error.code == caliper_codes::kPanelNotFound);

    draw(0, 0, {});
    const PageSnapshot first = b.read({{"window", "w1"}});
    REQUIRE(first.ink);
    CHECK(first.ink->panel == "chart");
    CHECK(first.ink->pixels == std::vector<float>(784));
    CHECK(first.ink->writable);
    CHECK(first.ink->taken.empty());
    CHECK_FALSE(b.read({{"window", "w1"}, {"known_ink", first.ink_version}}).ink);

    SUBCASE("A viewer and a window with another instrument get no ink") {
        CHECK(b.read(json::object(), CommandOrigin::viewer).ink_version.empty());
        CHECK_FALSE(b.read(json::object(), CommandOrigin::viewer).ink);
        CHECK(b.read({{"window", "w2"}, {"instrument", "scores"}}).ink_version.empty());
    }
    SUBCASE("A page that waits gets each later ink without its frame") {
        const PageSnapshot at = b.read({{"window", "w1"}});
        const CommandResult held = b.request({{"window", "w1"}, {"follow", true}, {"known_frame", at.frame_version},
            {"known_blueprint", at.blueprint_version}, {"known_tabs", at.tabs_version}, {"known_ink", at.ink_version}});
        REQUIRE(held.deferred);
        Error error;
        CHECK_FALSE(held.deferred->try_write(error));
        draw(0, 0, {});
        CHECK_FALSE(held.deferred->try_write(error));   // the same ink
        draw(0.5f, 0, {});
        REQUIRE(held.deferred->ready());
        const json answer = command_result_value(held);
        CHECK(answer.contains("ink"));
        CHECK_FALSE(answer.contains("frame"));
    }
    SUBCASE("The pad gets the inputs in order and says how much of them the ink has") {
        CHECK(send("w1", 1, "ink", points({{1, 2}})).ok);
        CHECK(send("w1", 1, "ink", points({{2, 2}, {3, 2}})).ok);
        const auto inputs = waiting();
        REQUIRE(inputs);
        REQUIRE(inputs->size() == 2);
        CHECK(inputs->front().begins());
        CHECK_FALSE(inputs->back().begins());
        CHECK(inputs->back().total == 3);
        // The pad painted the first input.
        auto frame = draw(0.5f, inputs->front().serial, {"w1"});
        CHECK(frame->ink->taken.at("w1") == PageInk::Taken{1, 1, true});
        REQUIRE(frame->stroke_inputs);
        CHECK(frame->stroke_inputs->size() == 1);
        frame = draw(0.75f, inputs->back().serial, {"w1"});
        CHECK(frame->ink->taken.at("w1") == PageInk::Taken{1, 3, true});
        CHECK_FALSE(frame->stroke_inputs);
        const PageSnapshot now = b.read({{"window", "w1"}, {"known_ink", first.ink_version}});
        REQUIRE(now.ink);
        CHECK(now.ink->pixels.front() == 0.75f);
        CHECK(now.ink->taken.at("w1") == PageInk::Taken{1, 3, true});
        CHECK(send("w1", 1, "release").ok);
        frame = draw(0.75f, waiting()->back().serial, {});
        CHECK(frame->ink->taken.at("w1") == PageInk::Taken{1, 3, false});
    }
    SUBCASE("The app window closes the gesture, and its later points go nowhere") {
        send("w1", 1, "ink", points({{1, 2}}));
        const auto serial = waiting()->back().serial;
        draw(0.5f, serial, {"w1"});
        draw(0.5f, serial, {});   // the cursor moved
        CHECK(b.s->publish_frame()->ink->taken.at("w1") == PageInk::Taken{1, 1, false});
        CHECK(send("w1", 1, "ink", points({{2, 2}})).ok);
        CHECK_FALSE(waiting());
        CHECK(send("w1", 2, "ink", points({{2, 2}})).ok);
        REQUIRE(waiting());
        CHECK(waiting()->front().begins());
    }
    SUBCASE("A stroke that lost its release closes with the next stroke of any page") {
        send("w1", 1, "ink", points({{1, 2}}));
        send("w2", 1, "ink", points({{5, 6}}));
        const auto inputs = waiting();
        REQUIRE(inputs->size() == 3);
        CHECK((*inputs)[1].window == "w1");
        CHECK((*inputs)[1].action == "release");
        CHECK((*inputs)[2].window == "w2");
    }
    SUBCASE("The end of the browser session closes the strokes of its pages") {
        b.s->keep_browser_windows("one");
        send("w1", 1, "ink", points({{1, 2}}));
        b.s->keep_browser_windows("two");
        REQUIRE(waiting()->size() == 2);
        CHECK(waiting()->back().action == "release");
    }
    SUBCASE("The pad goes away with the input that it did not paint") {
        send("w1", 1, "ink", points({{1, 2}}));
        b.s->set_page_ink(std::nullopt);
        CHECK_FALSE(waiting());
        CHECK(b.read({{"window", "w1"}}).ink_version.empty());
        const auto frame = draw(0, 0, {});
        CHECK(frame->ink->taken.at("w1") == PageInk::Taken{1, 1, false});
    }
    SUBCASE("A command that lacks the values of its action is refused") {
        CHECK(send("w1", 1, "ink").error.code == caliper_codes::kCommandInvalidArgs);
        CHECK(send("w1", 1, "stamp").error.code == caliper_codes::kCommandInvalidArgs);
        CHECK(send("w1", 1, "stamp", {{"digit", 3}}).ok);
        REQUIRE(waiting()->size() == 1);
        CHECK(waiting()->front().digit == 3);
        CHECK(waiting()->front().begins());
        auto other = json{{"window", "w1"}, {"panel", "other"}, {"gesture", 2}, {"action", "clear"}};
        CHECK(invoke(*b.s, "stroke.input", other).error.code == caliper_codes::kPanelNotFound);
    }
}

TEST_CASE("browser window: two windows with one instrument share its state") {
    Browser b("browser-window-shared");
    b.read({{"window", "w1"}, {"instrument", "scores"}});
    CHECK(b.s->publish_frame()->pages.empty());
    ok(*b.s, "state.set", {{"id", "level"}, {"value", 0.75}});

    // The app window goes to another instrument. The browser window keeps the page and its values.
    b.open("loss");
    const auto frame = b.s->publish_frame();
    CHECK(frame->blueprint->instrument == "loss");
    REQUIRE(frame->pages.count("scores"));
    CHECK(frame->page_of("scores").frame->states.at("level") == 0.75);
    CHECK(frame->page_of("scores").frame->kept_steps == std::vector<std::int64_t>{2, 3});

    b.open("scores");
    CHECK(b.s->publish_frame()->pages.empty());
    CHECK(b.s->publish_frame()->page->states.at("level") == 0.75);
}

TEST_CASE("browser window: the page follows a change of the saved instrument") {
    Browser b("browser-window-saved");
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    REQUIRE(b.s->publish_frame()->page_of("loss").blueprint->blueprint->instrument.title == "Loss");

    SUBCASE("another draft replaces the files") {
        ok(*b.s, "blueprint.new");
        ok(*b.s, "blueprint.set_text", {{"text", instrument("New Loss", "live:loss", 0.25)}});
        ok(*b.s, "instrument.save", {{"id", "loss"}, {"overwrite", true}});
        b.open("scores");
        CHECK(b.s->publish_frame()->page_of("loss").blueprint->blueprint->instrument.title == "New Loss");
    }
    SUBCASE("a removal ends the page, and its undo brings it back") {
        const auto held = b.hold("w1", "loss", b.read({{"window", "w1"}, {"instrument", "loss"}}));
        ok(*b.s, "instrument.remove", {{"id", "loss"}});
        CHECK_FALSE(b.shows("loss"));
        REQUIRE(held.deferred->ready());
        const json gone = command_result_value(held);
        CHECK(gone["displayed"] == false);
        CHECK_FALSE(gone.contains("blueprint"));
        ok(*b.s, "history.undo");
        CHECK(b.shows("loss"));
    }
    SUBCASE("a change outside the session shows after a reload of the page") {
        const std::string path = b.s->workspace() + "/" + ok(*b.s, "blueprint.get", {{"instrument", "loss"}})["path"].get<std::string>();
        REQUIRE_FALSE(read_text(path).empty());
        write_text(path, instrument("Edited", "live:loss", 0.25));
        CHECK(b.read({{"window", "w2"}, {"instrument", "loss"}}).frame);
        CHECK(b.s->publish_frame()->page_of("loss").blueprint->blueprint->instrument.title == "Edited");
    }
}

TEST_CASE("browser window: a staged draft of its instrument stays out of the page") {
    Browser b("browser-window-staged");
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    // A staged draft gets the instrument by a save. The next edit is in the draft and not in the file.
    ok(*b.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*b.s, "blueprint.set_text", {{"text", instrument("Saved", "live:loss", 0.25)}});
    ok(*b.s, "instrument.save", {{"id", "loss"}, {"overwrite", true}});
    ok(*b.s, "blueprint.set_text", {{"text", instrument("Draft", "live:other", 0.25)}});
    const auto frame = b.s->publish_frame();
    REQUIRE(frame->blueprint->instrument == "scores");
    REQUIRE(frame->editor.blueprint->blueprint->instrument.title == "Draft");
    const PageRead page = frame->page_of("loss");
    REQUIRE(page.blueprint);
    CHECK(page.blueprint->blueprint->instrument.title == "Saved");
    CHECK(page.frame->kept_steps == std::vector<std::int64_t>{1});
}

TEST_CASE("browser window: an unknown instrument is refused and makes no window") {
    Browser b("browser-window-unknown");
    const CommandResult result = b.request({{"window", "w1"}, {"instrument", "absent"}});
    CHECK_FALSE(result.ok);
    CHECK(result.error.code == caliper_codes::kInstrumentNotFound);
    CHECK_FALSE(b.s->has_browser_window());
}

TEST_CASE("browser window: a command and its events name their instrument") {
    Browser b("browser-window-commands");
    b.save("first", inputs("First", 0.25));
    b.save("second", inputs("Second", 0.5));
    b.read({{"window", "w1"}, {"instrument", "first"}});
    REQUIRE(b.s->publish_frame()->blueprint->instrument == "second");
    const auto start = b.s->events().read(0, {}, 1000).cursor;

    ok(*b.s, "state.set", {{"id", "level"}, {"value", 0.75}, {"instrument", "first"}});
    ok(*b.s, "control.set", {{"id", "gain"}, {"value", 7}, {"instrument", "first"}});
    ok(*b.s, "selection.input", {{"panel", "world"}, {"kind", "pick"}, {"fields", {{"entity", "land"}}}, {"instrument", "first"}});
    ok(*b.s, "state.set", {{"id", "level"}, {"value", 1.0}});

    const auto frame = b.s->publish_frame();
    const PageFrame& first = *frame->page_of("first").frame;
    CHECK(first.states.at("level") == 0.75);
    CHECK(first.controls.at("gain") == 7);
    CHECK(first.picks.at("world").entity == "land");
    CHECK(frame->page->states.at("level") == 1.0);
    CHECK(frame->page->controls.at("gain") == 2);
    CHECK(frame->page->picks.empty());
    CHECK(ok(*b.s, "state.get", {{"ids", {"level"}}, {"instrument", "first"}})["states"].at(0)["value"] == 0.75);
    CHECK(ok(*b.s, "selection.get", {{"panel", "world"}, {"instrument", "first"}})["fields"]["entity"] == "land");
    CHECK(ok(*b.s, "selection.get", {{"panel", "world"}})["fields"].is_null());

    std::vector<std::pair<EventKind, std::string>> named;
    for (const Event& e : b.s->events().read(start, {}, 1000).events)
        if (e.fields.contains("instrument") && e.kind != EventKind::blueprint)
            named.emplace_back(e.kind, e.fields["instrument"].get<std::string>());
    CHECK(named == std::vector<std::pair<EventKind, std::string>>{{EventKind::state, "first"}, {EventKind::control, "first"},
                                                                 {EventKind::pick, "first"}, {EventKind::state, "second"}});
}

TEST_CASE("browser window: a command keeps its work in an instrument that no window shows") {
    Browser b("browser-window-kept");
    b.save("first", inputs("First", 0.25));
    b.save("second", inputs("Second", 0.5));
    ok(*b.s, "state.set", {{"id", "level"}, {"value", 0.75}, {"instrument", "first"}});
    ok(*b.s, "control.set", {{"id", "gain"}, {"value", 7}, {"instrument", "first"}});
    CHECK(b.s->publish_frame()->pages.empty());
    b.open("first");
    CHECK(b.s->publish_frame()->page->states.at("level") == 0.75);
    CHECK(b.s->publish_frame()->page->controls.at("gain") == 7);
    CHECK(err(*b.s, "state.set", {{"id", "level"}, {"value", 0.75}, {"instrument", "absent"}}) ==
          caliper_codes::kInstrumentNotFound);
}

TEST_CASE("browser window: the cursor moves over the steps of the named instrument") {
    Browser b("browser-window-cursor");
    b.s->history().append_view("live:loss", 5, one_value(5));
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    // The app window keeps the steps 2 and 3, and the browser window keeps 1 and 5. The cursor is one step.
    const auto step = [&](json args) { return ok(*b.s, "cursor.step", std::move(args))["cursor"]["step"]; };
    CHECK(ok(*b.s, "cursor.set", {{"step", 1}, {"instrument", "loss"}})["cursor"]["step"] == 1);
    CHECK(step({{"count", 1}, {"instrument", "loss"}}) == 5);
    CHECK(step({{"count", -1}}) == 3);
    CHECK(step({{"count", -1}, {"instrument", "loss"}}) == 1);
    const auto frame = b.s->publish_frame();
    CHECK(frame->page->cursor.step == 2);   // the first step that it can show
    CHECK(frame->page_of("loss").frame->cursor.step == 1);
}

TEST_CASE("browser window: the play moves over the steps of the instrument that has the earliest one") {
    Browser b("browser-window-play");
    for (std::int64_t step = 4; step <= 10; ++step) b.s->history().append_view("live:loss", step, one_value(1));
    for (std::int64_t step : {8, 10}) b.s->history().append_view("live:scores", step, one_value(1));
    b.save("late", instrument("Late", "live:late", 0.5));
    b.save("text", "caliper_blueprint = 4\n[instrument]\ntitle = \"Text\"\n");
    b.s->history().append_view("live:late", 9, one_value(1));

    // The app window shows an instrument that starts later, or one without a source.
    std::string open;
    SUBCASE("a later start") { open = "late"; }
    SUBCASE("no source") { open = "text"; }
    b.open(open);
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    ok(*b.s, "cursor.set", {{"step", 4}, {"playing", true}, {"speed", 1}, {"instrument", "loss"}});
    const auto at = [&](const std::string& id) { return b.s->publish_frame()->page_of(id).frame->cursor.step; };
    REQUIRE(at("loss") == 4);
    b.s->publish_frame(1.0);
    CHECK(at("loss") == 5);
    b.s->publish_frame(2.0);
    CHECK(at("loss") == 7);
    CHECK(b.s->publish_frame()->page_of("loss").frame->cursor.playing);
    // The play ends at the latest step.
    b.s->publish_frame(3.0);
    CHECK(at("loss") == 10);
    CHECK(b.s->publish_frame()->page_of("loss").frame->cursor.live);
}

TEST_CASE("browser window: an evaluation reads the sources of the named instrument") {
    Browser b("browser-window-eval");
    EvalRun run;
    b.s->set_run_control(&run);
    b.s->data_sources().set(CatalogKind::live, std::make_shared<LiveValues>());
    const json args = {{"source", "data"}, {"shape", {1}}, {"instrument", "loss"}};
    CHECK(err(*b.s, "run.eval", args) == caliper_codes::kInterpretRefused);
    b.read({{"window", "w1"}, {"instrument", "loss"}});
    ok(*b.s, "run.eval", args);
    ok(*b.s, "run.eval", {{"source", "data"}, {"shape", {1}}});
    // The script gets the bytes of 1.0 and 3.0, and not the name of the instrument.
    CHECK(run.asked == std::vector<json>{{{"data_b64", {"AACAPw=="}}, {"shape", {1}}},
                                         {{"data_b64", {"AABAQA=="}}, {"shape", {1}}}});
    b.s->set_run_control(nullptr);
}
