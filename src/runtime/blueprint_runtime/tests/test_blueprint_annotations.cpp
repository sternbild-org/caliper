// Headless bound text checks use the current evaluation or its retained value.
// The test owns all sources and reads the result on the frame thread.
// The case of the suite "gpu" draws the layout shares into the offscreen canvas.
// With CALIPER_BLUEPRINT_TEST_DUMP=<folder> each image is kept as a PNG, to look at.
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"

#include "runtime/blueprint_runtime/blueprint_layout.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"

#include "core/stores/export_service.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"

#include <doctest/doctest.h>

#include <core/commands/command_table.h>
#include <core/commands/schema.h>
#include <core/session/blueprint_edit.h>
#include <core/session/event.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/shown_panel.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>

using namespace caliper_host;
using namespace blueprint_test;
using nlohmann::json;

namespace {

void dump(const Image& img, const std::string& name) {
    const char* dir = std::getenv(caliper_env::kBlueprintTestDump);
    if (!dir || !*dir || img.px.empty()) return;
    export_write_png_atomic(std::string(dir) + "/" + name + ".png", img.px.data(), (uint32_t)img.w, (uint32_t)img.h);
}

caliper_builder::blueprint::Reference ref(caliper_builder::blueprint::Reference::Kind kind, const std::string& target,
                                     json fallback, std::optional<std::string> field = std::nullopt) {
    caliper_builder::blueprint::Reference r;
    r.kind = kind;
    r.target = target;
    r.field = std::move(field);
    r.fallback = std::move(fallback);
    return r;
}

namespace cb = caliper_builder;
namespace bp = cb::blueprint;

class ScoreTable final : public cb::CatalogDataSource {
public:
    void append() { appended_ = true; }
    unsigned reads() const { return reads_; }

    std::uint64_t generation(const std::string&) override { return appended_ ? 2 : 1; }

    cb::ServedData read(const std::string& id, const cb::ServedRequest&) override {
        const auto version = generation(id);
        ++reads_;
        cb::ServedData data;
        data.tabular = true;
        data.generation = version;
        data.columns = {{"step", "BIGINT"}, {"score", "BIGINT"}};
        data.rows = json::array({{1, 17}, {3, 42}});
        if (version == 2) data.rows.push_back({4, 73});
        return data;
    }

private:
    std::atomic<bool> appended_{false};
    std::atomic<unsigned> reads_{0};
};

std::unique_ptr<cb::Session> score_session(const std::string& workspace) {
    cb::SessionOptions options;
    options.registry.check_results = true;
    auto opened = cb::Session::open(caliper_ui::luau_checks(), workspace, options);
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    return std::move(opened.session);
}

void add_score_readout(cb::Session& session, const char* catalog) {
    ok(session, "blueprint.new");
    ok(session, "source.add", {{"id", "metrics"}, {"catalog", catalog}});
    bp::Panel panel{"score", bp::Primitive::text};
    auto& label = panel.options.bound_text.emplace();
    label.format = "Score {v:d}";
    label.fields["v"] = std::string("metrics.score");
    ok(session, "panel.create", cb::panel_command_args(panel));
}

void finish_score_reads(cb::Session& session) {
    while (session.has_command_jobs()) {
        session.queue().wait_for_work();
        session.queue().drain();
    }
}

std::string shown_score(const bp::Blueprint& blueprint, const cb::PageFrame& frame) {
    const auto* panel = blueprint.find_panel("score");
    REQUIRE(panel);
    REQUIRE(panel->options.bound_text);
    std::vector<cb::CommandInvocation> commands;
    const BlueprintFrameInput input{blueprint, frame, commands};
    const auto* shown = cb::shown_panel(frame, panel->id);
    REQUIRE(shown);
    REQUIRE(shown->data());
    const auto prepared = prepare_panel(blueprint, *panel, *shown->data());
    return blueprint_bound_text_string(*panel->options.bound_text, {input, &prepared.text_columns});
}

std::unique_ptr<cb::Session> import_scores(const std::string& name, const std::string& query) {
    const auto workspace = fresh_dir(name);
    write_parquet(workspace + "/data/scores.parquet", query);
    auto session = score_session(workspace);
    const auto result = ok(*session, "data.import", {{"paths", {"data/scores.parquet"}}});
    REQUIRE(result.at("refused").empty());
    return session;
}

const char* const kTwoScores = "SELECT * FROM (VALUES (1, 17), (3, 42)) AS scores(step, score) ORDER BY step";

}  // namespace

TEST_CASE("a bound text reads its references' defaults without a session, and a dash for a missing value") {
    caliper_builder::blueprint::BoundText t;
    t.format = "Step {step:,d}  Loss {loss:.3f}  Token {token:d}";
    t.fields["step"] = ref(caliper_builder::blueprint::Reference::Kind::state, "cursor", 12000, "step");
    t.fields["token"] = ref(caliper_builder::blueprint::Reference::Kind::state, "token", 7);
    t.fields["loss"] = std::string("loss");
    const BlueprintLiveHost host;   // no session: references give their defaults
    const auto values = blueprint_bound_text_values(t, host);
    CHECK(values.at("step") == json(12000));
    CHECK(values.at("token") == json(7));
    CHECK(values.at("loss").is_null());
    CHECK(blueprint_bound_text_string(t, host, {}) == "Step 12,000  Loss \xE2\x80\x93  Token 7");
    // An extra field, such as a text panel's bound value.
    caliper_builder::blueprint::BoundText v;
    v.format = "Value {value:.2f}";
    CHECK(blueprint_bound_text_string(v, host, {{"value", 0.125}}) == "Value 0.12");
    // A format that does not parse gives no text.
    caliper_builder::blueprint::BoundText bad;
    bad.format = "{nope";
    CHECK(blueprint_bound_text_string(bad, host, {}).empty());
}

TEST_CASE("a histogram annotation reads the cursor, controls, picks and kept data from one frame") {
    namespace cb = caliper_builder;
    using Kind = cb::blueprint::Reference::Kind;
    cb::blueprint::Blueprint bp;
    cb::blueprint::Control gain;
    gain.id = "gain";
    gain.bind = "param:gain";
    bp.controls.push_back(gain);
    cb::PageFrame frame;
    frame.cursor.step = 17;
    frame.states["range"] = {2, 9};
    frame.controls["width"] = 0.5;
    frame.picks["points"].entity = "cloud";
    frame.run_state.emplace();
    frame.run_state->attached = true;
    cb::RunParam param;
    param.name = "gain";
    param.value = 1;
    param.pending = 2;
    frame.run_state->params.push_back(param);
    auto sample = cb::TensorData::allocate(cb::DType::f32, {1});
    REQUIRE(sample.error.ok());
    *reinterpret_cast<float*>(sample.tensor.mutable_data()) = 0.25f;
    frame.kept_values.push_back({"loss", 17, sample.tensor});

    std::vector<cb::CommandInvocation> commands;
    const BlueprintFrameInput host{bp, frame, commands};
    cb::blueprint::BoundText label;
    label.fields["step"] = ref(Kind::state, "cursor", 0, "step");
    label.fields["right"] = ref(Kind::state, "range", 0, "hi");
    label.fields["gain"] = ref(Kind::control, "gain", 0);
    label.fields["width"] = ref(Kind::control, "width", 0);
    label.fields["picked"] = ref(Kind::selection, "points", "", "entity");
    label.fields["missing"] = ref(Kind::state, "absent", 3);
    label.fields["loss"] = std::string("loss");
    const auto values = blueprint_bound_text_values(label, host);
    CHECK(values.at("step") == 17);
    CHECK(values.at("right") == 9);
    CHECK(values.at("gain") == 2);
    CHECK(values.at("width") == 0.5);
    CHECK(values.at("picked") == "cloud");
    CHECK(values.at("missing") == 3);
    CHECK(values.at("loss") == 0.25);
    label.format = "Step {step:d}  Loss {loss:.2f}  Value {value:d}";
    CHECK(blueprint_bound_text_string(label, host, {{"value", 9}}) == "Step 17  Loss 0.25  Value 9");
}

TEST_CASE("a plot click from the published frame puts one command in the outbox") {
    namespace cb = caliper_builder;
    const cb::blueprint::Blueprint bp;
    const cb::PageFrame frame;
    std::vector<cb::CommandInvocation> commands;
    const BlueprintFrameInput input{bp, frame, commands};
    AnnotationInput(input).pick("bins", "peak", 1.25, 3.0);
    REQUIRE(commands.size() == 1);
    CHECK(commands.front().name == "annotation.pick");
    CHECK(commands.front().source_panel == "bins");
    CHECK(commands.front().origin == cb::CommandOrigin::ui);
    CHECK(commands.front().args == json{{"panel", "bins"}, {"id", "peak"}, {"x", 1.25}, {"y", 3.0}});
}

TEST_CASE("a plot click on the live host sends a pick event that its schema accepts") {
    namespace cb = caliper_builder;
    struct Sent final : cb::EventSink {
        std::vector<cb::Event> events;
        std::uint64_t push(cb::Event event) override {
            events.push_back(std::move(event));
            return events.size();
        }
    } sent;
    BlueprintLiveHost host;
    host.events = &sent;
    AnnotationInput(host).pick("bins", "peak", 1.25, 3.0);
    REQUIRE(sent.events.size() == 1);
    sent.events[0].seq = 1;
    json event = cb::event_json(sent.events[0]);
    CHECK(event["position"] == json::array({1.25, 3.0}));
    const json schema = cb::find_command_descriptor("events.wait")->result["properties"]["events"]["items"];
    const cb::Error fault = cb::validate_command_value(schema, event, "event");
    CHECK_MESSAGE(fault.ok(), fault.where << ": " << fault.message);
    for (const json& position : {json::array({0.5, 1.0, -2.0}), json(nullptr)}) {
        event["position"] = position;
        CHECK(cb::validate_command_value(schema, event, "event").ok());
    }
}

// A bound text field reads an evaluation source by the rule of the resolver:
// the newest reply when the source states no history, also at a held cursor,
// and the reply kept at the cursor when it states history.
TEST_CASE("a bound text reads the newest evaluation reply at a held cursor, and a stated history its kept reply") {
    const caliper_builder::blueprint::Blueprint bp = parse(
        "caliper_blueprint = 4\n[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\n"
        "[[source]]\nid = \"score\"\ncatalog = \"live:eval.score\"\n"
        "[[source]]\nid = \"recorded\"\ncatalog = \"live:eval.score\"\nhistory = 64\n");
    auto one = [](float v) {
        caliper_builder::TensorResult r = caliper_builder::TensorData::allocate(caliper_builder::DType::f32, {1});
        REQUIRE(r.error.ok());
        *reinterpret_cast<float*>(r.tensor.mutable_data()) = v;
        return r.tensor;
    };
    caliper_builder::StepHistory history;
    history.configure(bp);
    history.append_view("live:loss", 10, one(0.5f));
    history.append_view("live:eval.score", 10, one(1));
    caliper_builder::CursorState hold;
    hold.live = false;
    hold.step = 10;
    REQUIRE(history.set_cursor(hold).step == 10);
    history.append_view("live:loss", 20, one(0.25f));
    history.append_view("live:eval.score", 20, one(2));

    caliper_builder::blueprint::BoundText t;
    t.format = "Now {now:.0f}  Then {then:.0f}";
    t.fields["now"] = std::string("score");
    t.fields["then"] = std::string("recorded");
    BlueprintLiveHost host;
    host.history = &history;
    host.blueprint = &bp;
    const auto values = blueprint_bound_text_values(t, host);
    CHECK(values.at("now") == json(2.0));
    CHECK(values.at("then") == json(1.0));
    CHECK(blueprint_bound_text_string(t, host, {}) == "Now 2  Then 1");
}

TEST_CASE("a bound evaluation text reads the live reply when its raw history exceeds the budget") {
    namespace cb = caliper_builder;
    const auto bp = parse("caliper_blueprint = 4\n[[source]]\nid = \"score\"\n"
                          "catalog = \"live:eval.score\"\n"
                          "transform = [{ op = \"slice\", axis = 0, index = 0 }]\n");
    auto value = cb::TensorData::allocate(cb::DType::f32, {32});
    REQUIRE(value.error.ok());
    auto* elements = reinterpret_cast<float*>(value.tensor.mutable_data());
    for (int i = 0; i < 32; ++i) elements[i] = float(i + 7);
    cb::StepHistory history(64);
    history.configure(bp);
    history.append_view("live:eval.score", 10, value.tensor);
    CHECK_FALSE(history.at("live:eval.score", 10).has_value());

    class LiveReply final : public cb::CatalogDataSource {
    public:
        cb::TensorData tensor;
        std::uint64_t generation(const std::string&) override { return 1; }
        cb::ServedData read(const std::string&, const cb::ServedRequest&) override {
            cb::ServedData data;
            data.tensor = tensor;
            data.step = 10;
            return data;
        }
    };
    auto live = std::make_shared<LiveReply>();
    live->tensor = value.tensor;
    cb::DataSources sources;
    REQUIRE(sources.set(cb::CatalogKind::live, live));
    BlueprintLiveHost host;
    host.history = &history;
    host.blueprint = &bp;
    host.sources = &sources;
    cb::blueprint::BoundText text;
    text.fields["score"] = std::string("score");
    CHECK(blueprint_bound_text_values(text, host).at("score") == json(7.0));
}

TEST_CASE("a bound text shows the last numeric table cell at the cursor in the published frame") {
    auto session = import_scores("bound-text-column", kTwoScores);
    ok(*session, "blueprint.new");
    ok(*session, "source.add", {{"id", "metrics"}, {"catalog", "table:scores"}});
    ok(*session, "source.add", {{"id", "query"}, {"sql", "SELECT step, score FROM scores ORDER BY step"}});
    const auto readout = [&](const char* id, const char* binding) {
        bp::Panel panel{id, bp::Primitive::text};
        auto& text = panel.options.bound_text.emplace();
        text.format = "Score {v:d}";
        text.fields["v"] = std::string(binding);
        ok(*session, "panel.create", cb::panel_command_args(panel));
    };
    readout("score", "metrics.score");
    readout("missing", "query.absent");
    bp::Panel control{"control", bp::Primitive::text};
    control.bind["value"].bindings = {"query.absent"};
    ok(*session, "panel.create", cb::panel_command_args(control));
    ok(*session, "instrument.save", {{"id", "report"}});
    session->publish_frame();
    finish_score_reads(*session);
    const auto stable = session->publish_frame();
    CHECK(session->publish_frame() == stable);
    CHECK_FALSE(session->has_command_jobs());

    const auto shown = session->open_blueprint();
    REQUIRE(shown);
    json known;
    const auto check = [&](json cursor, int expected) {
        cb::CommandInvocation invocation;
        invocation.name = "page.snapshot";
        invocation.args = cursor;
        invocation.origin = cb::CommandOrigin::ui;
        const auto answer = session->follow_job(session->invoke(std::move(invocation)));
        REQUIRE_MESSAGE(answer.ok, answer.error.message);
        const auto page = cb::page_snapshot_from_json(cb::command_result_value(answer));
        REQUIRE_MESSAGE(page.ok(), page.why);
        REQUIRE(page.snapshot.frame);
        cursor["panel"] = "score";
        if (!known.is_null()) cursor["known"] = known;
        const auto reply = ok(*session, "panel.data", cursor);
        CHECK(reply.at("data").at("fields").at("v") == expected);
        known = reply.at("version");
        cursor.erase("known");
        CHECK(shown_score(shown->blueprint, *page.snapshot.frame) == "Score " + std::to_string(expected));
        CHECK(page.snapshot.frame->kept_values.empty());
        cursor["panel"] = "control";
        const auto reference = ok(*session, "panel.data", cursor).at("error");
        REQUIRE(reference.at("code") == "resolve.unknown_column");
        cursor["panel"] = "missing";
        const auto missing = ok(*session, "panel.data", cursor);
        CHECK(missing.contains("error"));
        if (missing.contains("error")) CHECK(missing.at("error") == reference);
        REQUIRE(page.snapshot.frame->panels.size() == 3);
        const auto& error = page.snapshot.frame->panels.at(1)->error;
        CHECK(error.code == reference.at("code"));
        CHECK(error.where == reference.at("where"));
        CHECK(error.message == reference.at("message"));
    };
    check(json::object(), 42);
    check({{"cursor_step", 2}}, 17);
}

TEST_CASE("a bound metric keeps its last text while an updated table read waits") {
    auto session = score_session(fresh_dir("bound-metric-hold"));
    auto table = std::make_shared<ScoreTable>();
    REQUIRE(session->data_sources().set(cb::CatalogKind::metric, table));
    add_score_readout(*session, "metric:1/score");
    ok(*session, "instrument.save", {{"id", "report"}});

    session->publish_frame();
    finish_score_reads(*session);
    const auto ready = session->publish_frame();
    REQUIRE(ready->blueprint);
    REQUIRE(ready->page);
    const auto& blueprint = ready->blueprint->resolved;
    REQUIRE(shown_score(blueprint, *ready->page) == "Score 42");

    // The read can finish on the worker, but only the queue can give its reply to a frame.
    table->append();
    const auto pending = session->publish_frame();
    REQUIRE(pending->page);
    CHECK(session->has_command_jobs());
    CHECK(shown_score(blueprint, *pending->page) == "Score 42");
    const auto* before = cb::shown_panel(*ready->page, "score");
    const auto* held = cb::shown_panel(*pending->page, "score");
    REQUIRE(before);
    REQUIRE(held);
    CHECK(held->phase() == cb::ShownPanel::Phase::held);
    CHECK(held->data() == before->data());

    finish_score_reads(*session);
    const auto updated = session->publish_frame();
    REQUIRE(updated->page);
    CHECK(shown_score(blueprint, *updated->page) == "Score 73");
    CHECK(session->publish_frame() == updated);
    CHECK_FALSE(session->has_command_jobs());
    CHECK(table->reads() == 2);
}

TEST_CASE("the first panel.data for a saved bound text reads the column and known skips the read") {
    auto session = score_session(fresh_dir("saved-bound-score"));
    auto table = std::make_shared<ScoreTable>();
    REQUIRE(session->data_sources().set(cb::CatalogKind::metric, table));
    add_score_readout(*session, "metric:1/score");
    ok(*session, "instrument.save", {{"id", "report"}});
    ok(*session, "blueprint.new", {{"title", "Other"}});

    REQUIRE(table->reads() == 0);
    const json args = {{"instrument", "report"}, {"panel", "score"}};
    const auto first = ok(*session, "panel.data", args);
    CHECK(first.at("error").is_null());
    REQUIRE(first.at("data").is_object());
    CHECK(first.at("data").at("fields").at("v") == 42);
    CHECK(table->reads() == 1);

    auto known = args;
    known["known"] = first.at("version");
    const auto same = ok(*session, "panel.data", known);
    CHECK(same.at("unchanged") == true);
    CHECK(same.at("version") == first.at("version"));
    CHECK(same.at("data").is_null());
    CHECK_FALSE(session->has_command_jobs());
    CHECK(table->reads() == 1);
    table->append();
    const auto updated = ok(*session, "panel.data", known);
    REQUIRE(updated.at("data").is_object());
    CHECK(updated.at("data").at("fields").at("v") == 73);
    CHECK(updated.at("version") != first.at("version"));
    CHECK(table->reads() == 2);
}

TEST_CASE("an unknown annotation column gives the same diagnostic in the frame and in panel.data") {
    auto session = import_scores("annotation-column-error", kTwoScores);
    ok(*session, "blueprint.new");
    ok(*session, "source.add", {{"id", "metrics"}, {"sql", "SELECT step, score FROM scores ORDER BY step"}});
    bp::Panel series{"curve", bp::Primitive::series};
    series.bind["y"].bindings = {"metrics.score"};
    bp::Annotation threshold;
    threshold.id = "limit";
    threshold.kind = bp::AnnotationKind::threshold;
    threshold.axis = "y";
    threshold.value = 20;
    threshold.text = bp::BoundText{"Limit {v:d}", {{"v", std::string("metrics.absent")}}};
    series.annotations.push_back(std::move(threshold));
    ok(*session, "panel.create", cb::panel_command_args(series));
    ok(*session, "instrument.save", {{"id", "report"}});

    session->publish_frame();
    finish_score_reads(*session);
    const auto published = session->publish_frame();
    REQUIRE(published->page);
    const auto* shown = cb::shown_panel(*published->page, "curve");
    REQUIRE(shown);
    REQUIRE(shown->data());
    const auto& error = shown->data()->error;
    REQUIRE(error.code == "resolve.unknown_column");
    CHECK(error.where == "metrics.absent");
    CHECK_FALSE(error.message.empty());

    const auto answer = ok(*session, "panel.data", {{"panel", "curve"}});
    REQUIRE(answer.at("error").is_object());
    CHECK(answer.at("error") == json{{"code", error.code}, {"where", error.where}, {"message", error.message}});
}

TEST_CASE("a bound BIGINT column above two to the power of 53 keeps every digit") {
    auto session = import_scores("bound-column-integer",
        "SELECT step, step AS score FROM (VALUES (9007199254740992), (9007199254740993)) AS t(step) ORDER BY step");
    add_score_readout(*session, "table:scores");
    ok(*session, "source.add", {{"id", "clock"}, {"catalog", "live:loss"}, {"history", 2}});
    ok(*session, "instrument.save", {{"id", "report"}});

    session->publish_frame();
    finish_score_reads(*session);
    const auto published = session->publish_frame();
    REQUIRE(published->blueprint);
    REQUIRE(published->page);
    CHECK(shown_score(published->blueprint->resolved, *published->page) == "Score 9007199254740993");
    const auto reply = ok(*session, "panel.data", {{"panel", "score"}});
    const auto& value = reply.at("data").at("fields").at("v");
    REQUIRE(value.is_number_integer());
    CHECK(value.get<std::int64_t>() == 9007199254740993LL);

    // An adjacent stamp can have the same double representation as the cursor.
    auto& history = session->history();
    history.append_series("live:loss", 9007199254740992LL, 1.0);
    history.append_series("live:loss", 9007199254740993LL, 1.0);
    cb::CursorState held;
    held.live = false;
    held.step = 9007199254740992LL;
    REQUIRE(history.set_cursor(held).step == held.step);
    const auto earlier = session->publish_frame();
    REQUIRE(earlier->page);
    CHECK(shown_score(published->blueprint->resolved, *earlier->page) == "Score 9007199254740992");
}

TEST_SUITE("gpu") {

TEST_CASE("bound column text matches the published frame off screen live and at step two") {
    auto* offscreen = canvas();
    if (!offscreen) return;
    auto session = import_scores("offscreen-bound-column", kTwoScores);
    add_score_readout(*session, "table:scores");
    ok(*session, "source.add", {{"id", "clock"}, {"catalog", "live:loss"}, {"history", 2}});
    ok(*session, "instrument.save", {{"id", "report"}});
    session->history().append_series("live:loss", 2, 1.0);
    session->history().append_series("live:loss", 3, 1.0);

    OffscreenPanelRenderer renderer(offscreen);
    renderer.set_instrument_state(&session->values(), &session->open_history(), &session->data_sources());
    const auto draw = [&](const char* expected, bool live) {
        session->publish_frame();
        finish_score_reads(*session);
        const auto frame = session->publish_frame();
        REQUIRE(frame->blueprint);
        REQUIRE(frame->page);
        CHECK(frame->page->cursor.live == live);
        if (!live) CHECK(frame->page->cursor.step == 2);
        const auto& blueprint = frame->blueprint->resolved;
        const auto text = shown_score(blueprint, *frame->page);
        CHECK(text == expected);

        const auto data = session->resolve("score");
        REQUIRE_MESSAGE(data.error.ok(), data.error.message);
        const auto actual = renderer.render_panel(blueprint, data, 320, 160);
        REQUIRE_MESSAGE(actual.ok(), actual.error);
        auto reference = blueprint;
        reference.panels.front().options.bound_text = bp::BoundText{text, {}};
        const auto literal = renderer.render_panel(reference, data, 320, 160);
        REQUIRE_MESSAGE(literal.ok(), literal.error);
        const bool same_image = actual.png == literal.png;
        CHECK(same_image);
        return literal.png;
    };

    const auto live = draw("Score 42", true);
    ok(*session, "cursor.set", {{"step", 2}});
    const auto held = draw("Score 17", false);
    CHECK(live != held);
}

TEST_CASE("annotations: the layout shares at 2560 by 1440 and at 1440 by 900") {
    if (!canvas()) return;
    const caliper_builder::blueprint::Blueprint s = parse(R"toml(caliper_blueprint = 4
[[source]]
id = "w"
catalog = "tensor:w"
[[panel]]
id = "world"
primitive = "heatmap"
bind = { values = "w" }
[[panel]]
id = "detail"
primitive = "heatmap"
bind = { values = "w" }
[[panel]]
id = "loss"
primitive = "series"
bind = { y = "w" }
[[control]]
id = "lr"
kind = "slider"
bind = "value"
options = { min = 0.0, max = 1.0 }
[layout]
split = "vertical"
shares = [6, 3, 1]
children = [
  { split = "horizontal", shares = [3, 2], children = [{ panel = "world", min = [48, 20] }, "detail"] },
  "loss",
  "lr",
]
)toml");
    const BlueprintLook look = house_blueprint_look();
    for (const auto& [w, h] : {std::pair<float, float>{2560, 1440}, {1440, 900}}) {
        const BlueprintLayout l = compute_blueprint_layout(*s.layout, s, {0, 0, w, h}, BlueprintLayoutMetrics::for_text_scale(1.0f));
        const float k = 600.0f / w;   // drawn at 600 pixels wide
        const Image img = render(640, 400, [&](const ImRect& area) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(area.Min, area.Max, look.ground);
            for (const BlueprintLayoutPanel& p : l.panels) {
                const ImVec2 a(area.Min.x + 20 + p.rect.x * k, area.Min.y + 20 + p.rect.y * k);
                const ImVec2 b(a.x + p.rect.w * k, a.y + p.rect.h * k);
                dl->AddRectFilled(a, b, p.control ? look.plate_hover : look.plate);
                dl->AddRect(a, b, look.rule);
                const std::string t = p.id + " " + std::to_string((int)p.rect.w) + "x" + std::to_string((int)p.rect.h);
                dl->AddText(ImVec2(a.x + 4, a.y + 2), look.text, t.c_str());
            }
        });
        dump(img, "annot-layout-" + std::to_string((int)w) + "x" + std::to_string((int)h));
        CHECK(l.panels.size() == 4);
    }
}

}  // TEST_SUITE("gpu")
