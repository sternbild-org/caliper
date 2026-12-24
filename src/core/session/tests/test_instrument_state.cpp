// The state that a session keeps for each instrument of the open project. Values, controls and picks are
// the work of the person: they stay while the window shows another instrument, and they follow a rename and
// the first save of a draft. A staged draft of another instrument has a state of its own.
#include <doctest/doctest.h>

#include <memory>
#include <string>

#include <core/session/frame_snapshot.h>
#include <core/session/session.h>

#include "core/session/tests/helpers.h"

using namespace caliper_builder;
using namespace session_test;

namespace {

// Two instruments with the same input IDs and other defaults.
const char* const kDash = R"toml(caliper_blueprint = 4
[instrument]
title = "Dash"
[[state]]
id = "level"
type = "number"
default = 0.5
min = 0.0
max = 1.0
[[state]]
id = "mode"
type = "text"
default = "mean"
[[control]]
id = "gain"
kind = "slider"
bind = "value"
options = { min = 0, max = 10, value = 2 }
[[panel]]
id = "world"
primitive = "scene"
bind = { scene = "live:model" }
)toml";

const char* const kOther = R"toml(caliper_blueprint = 4
[instrument]
title = "Other"
[[state]]
id = "level"
type = "number"
default = 0.25
min = 0.0
max = 1.0
[[panel]]
id = "world"
primitive = "scene"
bind = { scene = "live:model" }
)toml";

struct Project {
    std::unique_ptr<Session> s;
    explicit Project(const std::string& name) : s(open_session(fresh_dir(name))) {
        save("other", kOther);
        save("dash", kDash);
    }
    void save(const std::string& id, const std::string& text) {
        ok(*s, "blueprint.new");
        ok(*s, "blueprint.set_text", {{"text", text}});
        ok(*s, "instrument.save", {{"id", id}});
    }
    void open(const std::string& id) { ok(*s, "instrument.open", {{"id", id}}); }
    void set(const std::string& id, const json& value) { ok(*s, "state.set", {{"id", id}, {"value", value}}); }
    json level() { return ok(*s, "state.get", {{"ids", {"level"}}})["states"].at(0)["value"]; }
    const PageFrame& page() {
        frame = s->publish_frame();
        REQUIRE(frame->page);
        return *frame->page;
    }
    std::shared_ptr<const FrameSnapshot> frame;
};

}  // namespace

TEST_CASE("instrument state: the work of the person stays while another instrument is open") {
    Project p("instrument-state-return");
    p.set("level", 0.75);
    ok(*p.s, "control.set", {{"id", "gain"}, {"value", 7}});
    PickFields pick;
    pick.entity = "land";
    p.s->values().record_pick("world", pick, CommandOrigin::ui, nullptr);

    p.open("other");
    CHECK(p.level() == 0.25);
    CHECK(p.page().picks.empty());
    p.set("level", 0.125);

    p.open("dash");
    CHECK(p.level() == 0.75);
    const PageFrame& page = p.page();
    CHECK(page.states.at("level") == 0.75);
    CHECK(page.controls.at("gain") == 7);
    REQUIRE(page.picks.count("world") == 1);
    CHECK(page.picks.at("world").entity == "land");

    // A second open of the same instrument is no new start.
    p.open("dash");
    CHECK(p.level() == 0.75);
    p.open("other");
    CHECK(p.level() == 0.125);
}

TEST_CASE("instrument state: a draft keeps its values through its first save and an undo that opens it again") {
    Project p("instrument-state-draft");
    ok(*p.s, "blueprint.new");
    ok(*p.s, "blueprint.set_text", {{"text", kDash}});
    p.set("level", 1.0);
    p.open("other");
    ok(*p.s, "history.undo");
    REQUIRE_FALSE(p.s->open_blueprint()->id);
    CHECK(p.level() == 1.0);

    ok(*p.s, "instrument.save", {{"id", "copy"}});
    CHECK(p.level() == 1.0);
    p.open("other");
    p.open("copy");
    CHECK(p.level() == 1.0);
}

TEST_CASE("instrument state: a rename moves the values of an open and of a closed instrument") {
    Project p("instrument-state-rename");
    p.set("level", 0.75);
    ok(*p.s, "instrument.rename", {{"id", "dash"}, {"to", "board"}});
    CHECK(p.level() == 0.75);
    p.open("other");
    ok(*p.s, "instrument.rename", {{"id", "board"}, {"to", "panel"}});
    p.open("panel");
    CHECK(p.level() == 0.75);
}

TEST_CASE("instrument state: a removal ends the values of a closed instrument and leaves them to an open draft") {
    Project p("instrument-state-remove");
    p.set("level", 0.75);
    p.open("other");
    ok(*p.s, "instrument.remove", {{"id", "dash"}});
    ok(*p.s, "history.undo");
    p.open("dash");
    CHECK(p.level() == 0.5);

    p.set("level", 1.0);
    ok(*p.s, "instrument.remove", {{"id", "dash"}});
    REQUIRE_FALSE(p.s->open_blueprint()->id);
    CHECK(p.level() == 1.0);
    ok(*p.s, "history.undo");
    CHECK(p.s->open_blueprint()->id == std::optional<std::string>("dash"));
    CHECK(p.level() == 1.0);
}

TEST_CASE("instrument state: a staged draft has its own values while the window shows another instrument") {
    Project p("instrument-state-staged");
    p.set("level", 0.75);
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", kOther}});
    p.set("level", 0.125);
    CHECK(p.page().states.at("level") == 0.75);
    REQUIRE(p.frame->editor.page);
    CHECK(p.frame->editor.page->states.at("level") == 0.125);

    // The window shows a draft with no ID, and the next staged draft replaces the document again.
    ok(*p.s, "blueprint.new");
    ok(*p.s, "blueprint.set_text", {{"text", kDash}});
    p.set("level", 1.0);
    ok(*p.s, "blueprint.new", {{"title", "Next"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", kOther}});
    CHECK(p.page().states.at("level") == 1.0);
    CHECK(p.frame->editor.page->states.at("level") == 0.25);
}

TEST_CASE("instrument state: the window reads its own defaults for inputs that a staged edit removed or changed") {
    Project p("instrument-state-staged-edit");
    p.set("level", 0.75);
    p.set("mode", "norm");
    std::string text = kDash;
    const auto replace = [&](const std::string& from, const std::string& to) {
        const auto at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
    };
    replace("id = \"mode\"\ntype = \"text\"\ndefault = \"mean\"", "id = \"mode\"\ntype = \"integer\"\ndefault = 3");
    replace("[[control]]\nid = \"gain\"", "[[control]]\nid = \"scale\"");
    ok(*p.s, "blueprint.set_text", {{"text", text}, {"staged", true}});
    const PageFrame& shown = p.page();
    CHECK(shown.states.at("level") == 0.75);
    CHECK(shown.states.at("mode") == "mean");
    CHECK(shown.controls.at("gain") == 2);
    REQUIRE(p.frame->editor.page);
    CHECK(p.frame->editor.page->states.at("level") == 0.75);
    CHECK(p.frame->editor.page->states.at("mode") == 3);
    CHECK(p.frame->editor.page->controls.at("scale") == 2);
}

TEST_CASE("instrument state: the refusal of a panel ends when the window leaves the instrument") {
    Project p("instrument-state-notice");
    p.page();
    p.s->note_page_command("world", "run.pause", Error("run.not_attached", "No script is attached."));
    p.s->queue().drain();
    REQUIRE(p.page().notices.count("world") == 1);
    p.open("other");
    CHECK(p.page().notices.empty());
    p.open("dash");
    CHECK(p.page().notices.empty());
}

TEST_CASE("instrument state: the preview of a local file reads its own start values") {
    Project p("instrument-state-file");
    p.set("level", 0.75);
    auto parsed = blueprint::parse_toml(kOther);
    REQUIRE(parsed.ok());
    const auto file = std::make_shared<const blueprint::Blueprint>(parsed.blueprint);
    p.s->show_window_file(file);
    CHECK(p.page().states.at("level") == 0.75);
    REQUIRE(p.frame->file.frame);
    CHECK(p.frame->file.frame->states.at("level") == 0.25);
}
