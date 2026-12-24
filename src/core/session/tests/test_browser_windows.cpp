// The windows of the browser session (page.snapshot with `window`). Each window shows its own instrument, and
// one publication holds a whole page for each shown instrument. A window ends with its held request, with
// another choice or with its browser session, and never after a time.
#include <doctest/doctest.h>

#include <memory>
#include <string>

#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/session.h>

#include "core/session/tests/helpers.h"
#include "protocol/caliper_codes.gen.h"

using namespace caliper_builder;
using namespace session_test;

namespace {

std::string instrument(const std::string& title, const std::string& source, double level) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"" + title + "\"\n[[source]]\nid = \"data\"\ncatalog = \"" +
           source + "\"\n[[state]]\nid = \"level\"\ntype = \"number\"\ndefault = " + std::to_string(level) +
           "\nmin = 0.0\nmax = 1.0\n[[panel]]\nid = \"chart\"\nprimitive = \"series\"\nbind = { y = \"data\" }\n";
}

TensorData one_value(float value) {
    std::vector<std::uint8_t> bytes(sizeof value);
    std::memcpy(bytes.data(), &value, sizeof value);
    TensorResult r = TensorData::from_bytes(DType::f32, {1}, std::move(bytes));
    REQUIRE(r.error.ok());
    return r.tensor;
}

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
