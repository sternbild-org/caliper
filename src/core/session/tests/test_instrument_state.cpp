// The state that a session keeps for each instrument of the open project. Values, controls and picks are
// the work of the person: they stay while the window shows another instrument, and they follow a rename and
// the first save of a draft. A staged draft of another instrument has a state of its own.
#include <doctest/doctest.h>

#include <memory>
#include <string>

#include <core/session/frame_snapshot.h>
#include <core/session/history.h>
#include <core/session/session.h>

#include "core/session/tests/helpers.h"
#include "../../../../tests/support/gfx/example_pieces.h"   // a piece with a published resource

#include <compute/programs/pieces.h>

using namespace caliper_builder;
using namespace session_test;

namespace {

// Two instruments with the same input IDs and other defaults.
const std::string kDash = R"toml(caliper_blueprint = 4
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
)toml" + panel_text("world", "scene", "scene = \"live:model\"");

const std::string kOther = R"toml(caliper_blueprint = 4
[instrument]
title = "Other"
[[state]]
id = "level"
type = "number"
default = 0.25
min = 0.0
max = 1.0
)toml" + panel_text("world", "scene", "scene = \"live:model\"");

blueprint::Blueprint parsed(const std::string& text) {
    blueprint::ParseResult result = blueprint::parse_toml(text);
    REQUIRE_MESSAGE(result.ok(), text);
    return std::move(result.blueprint);
}

// A host whose offscreen check finds no fault, thus a staged edit appears.
class CheckHost : public SessionHost {
public:
    CommandOutput app_info() override { return none(); }
    CommandOutput app_instruments() override { return none(); }
    CommandOutput app_launch(const std::string&) override { return none(); }
    CommandOutput render_panel(const blueprint::Blueprint&, const PanelData&, int, int) override { return none(); }
    CommandOutput capture_frame() override { return none(); }
    CommandOutput check_blueprint(const blueprint::Blueprint& bp, const std::vector<PanelData>&, int width, int height,
                                  const BlueprintCheckOptions&) override {
        json panels = json::array();
        for (const auto& panel : bp.panels)
            panels.push_back({{"id", panel.id}, {"primitive", blueprint::to_string(panel.primitive)}, {"width", 1},
                              {"height", 1}, {"frame_ms", 0.0}, {"peak_heap_bytes", 0}, {"heap_growth_bytes", 0},
                              {"guard_usage", json::object()}, {"runtime_error", ""}, {"png_base64", ""},
                              {"clipped_text", json::array()}, {"overlapping_text", json::array()},
                              {"missing_sources", json::array()}, {"empty_sources", json::array()},
                              {"nan_sources", json::array()}});
        return CommandOutput::ok({{"panels", panels}, {"can_evaluate", false}, {"width", width},
                                  {"height", height}, {"fixture", "live"}});
    }

private:
    static CommandOutput none() { return CommandOutput::fail(Error("test.none", "Not in this test.")); }
};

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
    void accept_edit() {
        s->set_host(std::make_shared<CheckHost>());
        const json out = ok(*s, "blueprint.check");
        REQUIRE_MESSAGE(out["revealed"] == true, out.dump());
    }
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

TEST_CASE("blueprint.check returns the draw context from SessionHost without extra checks") {
    auto session = open_session(fresh_dir("check-draw-context"));
    session->set_host(std::make_shared<CheckHost>());
    // The window differs from the default size and from the single pixel of the panel.
    const json result = ok(*session, "blueprint.check", {{"text", kDash}, {"width", 960}, {"height", 600}},
                           CommandOrigin::mcp);
    REQUIRE(result.at("ok") == true);
    REQUIRE(result.at("runtime_errors").empty());
    REQUIRE(result.at("checks").empty());
    CHECK(result.value("can_evaluate", json{}) == false);
    CHECK(result.value("width", json{}) == 960);
    CHECK(result.value("height", json{}) == 600);
    CHECK(result.value("fixture", json{}) == "live");
}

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

namespace {

std::string with_source(const std::string& blueprint, const std::string& id, const std::string& catalog, int history = 64) {
    return blueprint + ("[[source]]\nid = \"" + id + "\"\ncatalog = \"" + catalog +
                        "\"\nhistory = " + std::to_string(history) + "\n");
}

TensorData one_value(float value) {
    TensorResult r = TensorData::allocate(DType::f32, {1});
    REQUIRE(r.error.ok());
    *reinterpret_cast<float*>(r.tensor.mutable_data()) = value;
    return r.tensor;
}

}  // namespace

TEST_CASE("instrument state: the window keeps the steps of its sources while a draft with the same source ID waits") {
    Project p("instrument-state-sources");
    p.save("shown", with_source(kDash, "act", "live:act"));
    p.s->history().append_view("live:act", 1, one_value(1));
    p.s->history().append_view("live:other", 1, one_value(2));
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", with_source(kOther, "act", "live:other")}});
    REQUIRE(p.s->history().at("act", 1));
    CHECK(p.s->history().at("act", 1)->second.element(0) == 1);
    REQUIRE(p.s->open_history().at("act", 1));
    CHECK(p.s->open_history().at("act", 1)->second.element(0) == 2);
}

TEST_CASE("instrument state: evaluations stay with a closed instrument and a renamed one, and a removal ends them") {
    Project p("instrument-state-evaluations");
    p.save("shown", with_source(kDash, "eval_result", "live:eval.classification"));
    p.s->history().append_view("live:eval.classification", 3, one_value(4));
    const auto kept = [&] { return p.s->history().at("eval_result", 3).has_value(); };
    REQUIRE(kept());
    p.open("other");
    CHECK_FALSE(kept());
    ok(*p.s, "instrument.rename", {{"id", "shown"}, {"to", "board"}});
    p.open("board");
    CHECK(kept());
    ok(*p.s, "instrument.rename", {{"id", "board"}, {"to", "panel"}});
    p.open("other");
    p.open("panel");
    CHECK(kept());

    p.open("other");
    ok(*p.s, "instrument.remove", {{"id", "panel"}});
    ok(*p.s, "history.undo");
    p.open("panel");
    CHECK_FALSE(kept());
}

TEST_CASE("instrument state: a draft saved over the instrument of the window gives the window its values and sources") {
    Project p("instrument-state-save-over");
    p.save("shown", with_source(kDash, "act", "live:act"));
    p.s->history().append_view("live:act", 1, one_value(1));
    p.s->history().append_view("live:other", 1, one_value(2));
    p.set("level", 0.75);
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", with_source(kDash, "act", "live:other")}});
    p.set("level", 1.0);
    CHECK(p.page().states.at("level") == 0.75);
    ok(*p.s, "instrument.save", {{"id", "shown"}, {"overwrite", true}});
    // The draft is this instrument now, and it still waits. The work is one, and the window keeps its sources.
    CHECK(p.page().states.at("level") == 1.0);
    REQUIRE(p.s->history().at("act", 1));
    CHECK(p.s->history().at("act", 1)->second.element(0) == 1);
    p.accept_edit();
    CHECK(p.page().states.at("level") == 1.0);
    REQUIRE(p.s->history().at("act", 1));
    CHECK(p.s->history().at("act", 1)->second.element(0) == 2);
}

TEST_CASE("instrument state: the held step returns with the instrument that keeps it") {
    Project p("instrument-state-cursor");
    p.save("short", with_source(kOther, "act", "live:act", 4));
    p.save("deep", with_source(kDash, "act", "live:act", 16));
    for (int step = 1; step <= 10; ++step) p.s->history().append_view("live:act", step, one_value(float(step)));
    const auto step = [&] { return ok(*p.s, "cursor.get")["cursor"]["step"].get<int>(); };
    ok(*p.s, "cursor.set", {{"step", 2}});
    CHECK(p.page().cursor.step == 2);
    p.open("short");
    CHECK(step() == 7);
    CHECK(p.page().cursor.step == 7);
    p.open("deep");
    CHECK(step() == 2);
    CHECK(p.page().cursor.step == 2);

    // A move starts at the step that the window shows.
    p.open("short");
    CHECK(ok(*p.s, "cursor.step", {{"count", 1}})["cursor"]["step"] == 8);
    p.open("deep");
    CHECK(step() == 8);
}

TEST_CASE("instrument state: the window and a staged draft each read the cursor within their own steps") {
    Project p("instrument-state-cursor-draft");
    p.save("deep", with_source(kDash, "act", "live:act", 16));
    for (int step = 1; step <= 10; ++step) p.s->history().append_view("live:act", step, one_value(float(step)));
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", with_source(kOther, "act", "live:act", 4)}});
    CHECK(ok(*p.s, "cursor.set", {{"step", 2}})["cursor"]["step"] == 2);
    CHECK(p.page().cursor.step == 2);
    CHECK(p.s->history().cursor().step == 2);
    CHECK(p.s->open_history().cursor().step == 7);
    CHECK(ok(*p.s, "cursor.step", {{"count", 1}})["cursor"]["step"] == 3);
}

TEST_CASE("instrument state: program.read takes its default step from the open draft and not from the window") {
    Project p("instrument-state-program-read");
    p.save("deep", with_source(kDash, "act", "live:act", 16));
    for (int step = 1; step <= 10; ++step) p.s->history().append_view("live:act", step, one_value(float(step)));
    blueprint::Blueprint draft = parsed(with_source(kOther, "act", "live:act", 4));
    blueprint::Piece piece = caliper_test_pieces::ring_arcs();
    piece.hash = programs::piece_hash(piece);
    draft.pieces.push_back(piece);
    blueprint::Program program;
    program.id = "tower";
    program.panel = "world";
    blueprint::PieceRef pin;
    pin.name = piece.name;
    pin.version = piece.version;
    pin.hash = piece.hash;
    pin.from = blueprint::PieceFrom::inline_piece;
    program.piece = pin;
    draft.programs.push_back(program);
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", blueprint::to_toml(draft)}});
    for (int step = 7; step <= 10; ++step) {
        ResourceVersion v;
        v.step = step;
        v.count = 1;
        v.stride = 24;
        v.bytes = std::make_shared<std::vector<std::uint8_t>>(24);
        p.s->history().append_resource("tower", "arcs", 4, {}, v);
    }
    // The window holds step 2. The draft keeps the steps from 7.
    ok(*p.s, "cursor.set", {{"step", 2}});
    CHECK(ok(*p.s, "cursor.get")["cursor"]["step"] == 2);
    CHECK(ok(*p.s, "program.read", {{"id", "tower"}, {"resource", "arcs"}})["step"] == 7);
}

TEST_CASE("instrument state: the window has the values and the sources of a staged draft that a check shows") {
    Project p("instrument-state-shown-draft");
    p.save("shown", with_source(kDash, "act", "live:act"));
    p.s->history().append_view("live:act", 1, one_value(1));
    p.s->history().append_view("live:other", 1, one_value(2));
    p.set("level", 0.75);
    ok(*p.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    ok(*p.s, "blueprint.set_text", {{"text", with_source(kOther, "act", "live:other")}});
    p.set("level", 1.0);
    CHECK(p.page().states.at("level") == 0.75);
    p.accept_edit();
    CHECK(p.page().states.at("level") == 1.0);
    REQUIRE(p.s->history().at("act", 1));
    CHECK(p.s->history().at("act", 1)->second.element(0) == 2);
}

namespace {

// Three sources that a staged edit changes in its three ways, one that it leaves, and the evaluations.
std::string edit_text(const std::string& catalog, int depth, int first, const std::string& state) {
    return "caliper_blueprint = 4\n[instrument]\ntitle = \"Edited\"\n" + state +
           "[[source]]\nid = \"act\"\ncatalog = \"" + catalog + "\"\nhistory = 8\n"
           "[[source]]\nid = \"deep\"\ncatalog = \"live:act\"\nhistory = " + std::to_string(depth) + "\n"
           "[[source]]\nid = \"part\"\ncatalog = \"live:pair\"\nhistory = 8\n"
           "transform = [{ op = \"slice\", axis = 0, index = " + std::to_string(first) + " }]\n"
           "[[source]]\nid = \"same\"\ncatalog = \"live:pair\"\nhistory = 8\n"
           "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.classification\"\nhistory = 8\n" +
           panel_text("map", "heatmap", "values = \"act\"");
}

TensorData values_of(std::vector<float> values) {
    TensorResult r = TensorData::allocate(DType::f32, {static_cast<std::int64_t>(values.size()), 1});
    REQUIRE(r.error.ok());
    std::copy(values.begin(), values.end(), reinterpret_cast<float*>(r.tensor.mutable_data()));
    return r.tensor;
}

// The streams of the test. A held step reads the history and not these values.
class NoLiveValues : public CatalogDataSource {
public:
    std::uint64_t generation(const std::string&) override { return 1; }
    ServedData read(const std::string&, const ServedRequest&) override { return {}; }
};

struct StagedEdit : Project {
    explicit StagedEdit(const std::string& name) : Project(name) {
        const std::string level = "[[state]]\nid = \"level\"\ntype = \"number\"\ndefault = 0.5\nmin = 0.0\nmax = 1.0\n";
        s->data_sources().set(CatalogKind::live, std::make_shared<NoLiveValues>());
        saved = edit_text("live:act", 2, 0, level);
        edited = edit_text("live:other", 8, 1, level);
        save("shown", saved);
        for (int step = 1; step <= 4; ++step) add(step);
        set("level", 0.75);
        ok(*s, "blueprint.set_text", {{"text", edited}, {"staged", true}});
    }
    void add(int step) {
        const float v = float(step);
        s->history().append_view("live:act", step, values_of({v}));
        s->history().append_view("live:other", step, values_of({-v}));
        s->history().append_view("live:pair", step, values_of({v, 10 * v}));
        s->history().append_view("live:eval.classification", step, values_of({100 * v}));
    }
    static double value(StepHistorySource& h, const char* source, int step) {
        const auto found = h.at(source, step);
        REQUIRE(found);
        return found->second.element(0);
    }
    static std::size_t steps(StepHistorySource& h, const char* source) { return h.window(source, 0, 100).size(); }
    std::string saved, edited;
};

}  // namespace

TEST_CASE("instrument state: the window and a staged edit of its instrument each read their own sources") {
    StagedEdit p("instrument-state-edit");
    p.add(5);   // the run goes on while the edit waits
    StepHistorySource& window = p.s->history();
    StepHistorySource& edit = p.s->open_history();
    CHECK(p.value(window, "act", 5) == 5);
    CHECK(p.value(edit, "act", 5) == -5);
    CHECK(p.value(window, "part", 3) == 3);
    CHECK(p.value(edit, "part", 3) == 30);
    CHECK(p.steps(window, "deep") == 2);
    CHECK(p.steps(edit, "deep") == 5);
    // Both read what the edit leaves as it is. The work of the person is one.
    for (StepHistorySource* h : {&window, &edit}) {
        CHECK(p.value(*h, "same", 4) == 4);
        CHECK(p.value(*h, "eval_result", 4) == 400);
        CHECK(p.steps(*h, "eval_result") == 5);
    }
    CHECK(p.page().states.at("level") == 0.75);

    // The panels of the two pages in one frame, at a held step.
    ok(*p.s, "cursor.set", {{"step", 4}});
    const auto shown = p.s->resolve_displayed("map");
    const auto opened = p.s->resolve("map");
    REQUIRE_MESSAGE(shown.slots.size() == 1, shown.error.message);
    REQUIRE(opened.slots.size() == 1);
    CHECK(shown.slots[0].tensor.element(0) == 4);
    CHECK(opened.slots[0].tensor.element(0) == -4);
    p.page();
    REQUIRE(p.frame->editor.page);
    CHECK(p.frame->blueprint->blueprint->sources.at(0).catalog == "live:act");
    CHECK(p.frame->editor.blueprint->blueprint->sources.at(0).catalog == "live:other");
}

TEST_CASE("instrument state: the window takes the sources of a staged edit that it accepts, and evaluations stay") {
    StagedEdit p("instrument-state-edit-accepted");
    p.accept_edit();
    p.page();
    for (StepHistorySource* h : {static_cast<StepHistorySource*>(&p.s->history()), &p.s->open_history()}) {
        CHECK(p.value(*h, "act", 4) == -4);
        CHECK(p.value(*h, "part", 3) == 30);
        CHECK(p.steps(*h, "deep") == 4);
        CHECK(p.value(*h, "eval_result", 1) == 100);
        CHECK(p.steps(*h, "eval_result") == 4);
    }
    CHECK(p.page().states.at("level") == 0.75);
}

TEST_CASE("instrument state: the window keeps its sources and evaluations when a staged edit goes") {
    StagedEdit p("instrument-state-edit-refused");
    ok(*p.s, "history.undo");
    p.page();
    for (StepHistorySource* h : {static_cast<StepHistorySource*>(&p.s->history()), &p.s->open_history()}) {
        CHECK(p.value(*h, "act", 4) == 4);
        CHECK(p.value(*h, "part", 3) == 3);
        CHECK(p.steps(*h, "deep") == 2);
        CHECK(p.value(*h, "eval_result", 1) == 100);
        CHECK(p.steps(*h, "eval_result") == 4);
    }
}

TEST_CASE("A suspended check reveals only the draft that it drew") {
    struct PendingHost final : CheckHost {
        std::shared_ptr<CommandOutput::Read> read = std::make_shared<CommandOutput::Read>();

        CommandOutput check_blueprint(const blueprint::Blueprint& bp, const std::vector<PanelData>& panels,
                                      int width, int height, const BlueprintCheckOptions& options) override {
            auto answer = CheckHost::check_blueprint(bp, panels, width, height, options);
            read->resume = [answer = std::move(answer)] { return answer; };
            CommandOutput out;
            out.read = read;
            return out;
        }
    };
    auto session = open_session(fresh_dir("instrument-state-pending-check"));
    auto host = std::make_shared<PendingHost>();
    session->set_host(host);
    ok(*session, "blueprint.new");
    ok(*session, "blueprint.set_text", {{"text", kDash}, {"staged", true}});
    auto& queue = session->queue();
    queue.bind_to_current_thread([](auto) { return true; });
    CommandInvocation check;
    check.name = "blueprint.check";
    auto result = queue.submit(check);
    REQUIRE(queue.drain() == 1);
    REQUIRE(host->read->resume != nullptr);
    REQUIRE(queue.drain() == 0);

    bool changed = false;
    SUBCASE("The same draft") {}
    SUBCASE("An edit while the check waits") {
        ok(*session, "blueprint.set_text", {{"text", kOther}, {"staged", true}});
        changed = true;
    }
    host->read->ready->store(true);
    REQUIRE(queue.drain() == 1);
    const auto answer = result.get();
    REQUIRE(answer.ok);
    CHECK(answer.result()["ok"] == true);
    CHECK(answer.result()["revealed"] == !changed);
    CHECK(answer.result()["staged"] == changed);
}
