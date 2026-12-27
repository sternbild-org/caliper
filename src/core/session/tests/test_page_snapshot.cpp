// Tests of page.snapshot (page_snapshot.h), the snapshot of the session that Caliper Web's instrument
// page draws from: every part reads back to the same values, the command gives the open instrument's
// blueprint part and frame part, leaves out a part whose version the page has, reads at the page's own
// held cursor, and reads a saved instrument that is not open as panel.data does, with nothing beyond it.
#include <compute/programs/pieces.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/panel_data.h>
#include <core/session/panel_snapshot.h>
#include <core/session/piece_commands.h>
#include <core/session/session.h>

#include <doctest/doctest.h>

#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <vector>

#include "core/session/tests/helpers.h"
#include "core/session/tests/parquet_writer.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

const char* const kInstrument = R"toml(caliper_blueprint = 4
[instrument]
title = "Run 42"
[[source]]
id = "metrics"
catalog = "table:run42_metrics"
[[state]]
id = "level"
type = "number"
default = 0.5
min = 0.0
max = 1.0
[[panel]]
id = "curves"
primitive = "series"
title = "Loss and accuracy"
bind = { x = "metrics.step", y = ["metrics.loss", "metrics.accuracy"] }
[[panel]]
id = "rows"
primitive = "table"
bind = { rows = "metrics" }
)toml";

// kInstrument with an empty scene panel for the programs of a test.
blueprint::Blueprint instrument_with_scene() {
    blueprint::ParseResult parsed = blueprint::parse_toml(kInstrument);
    REQUIRE(parsed.ok());
    blueprint::Panel world;
    world.id = "world";
    world.primitive = blueprint::Primitive::scene;
    parsed.blueprint.panels.push_back(std::move(world));
    return std::move(parsed.blueprint);
}

// kInstrument with its chart on a source of the run, thus the chart waits for data.
std::string live_instrument() {
    std::string text = kInstrument;
    const std::string bind = R"(x = "metrics.step", y = ["metrics.loss", "metrics.accuracy"])";
    const auto at = text.find(bind);
    REQUIRE(at != std::string::npos);
    text.replace(at, bind.size(), R"(y = "loss")");
    return text + "[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\n";
}

struct Fixture {
    std::string ws;
    std::unique_ptr<Session> s;
    explicit Fixture(const std::string& name, SessionOptions options = {}) {
        ws = fresh_dir(name) + "/workspace";
        write_parquet(ws + "/data/run42_metrics.parquet",
                      "SELECT range AS step, 1.0 / CAST(range + 1 AS DOUBLE) AS loss, "
                      "CAST(range AS DOUBLE) / 10 AS accuracy FROM range(10)");
        s = open_session(ws, std::move(options));
        ok(*s, "data.import", {{"paths", {"data/run42_metrics.parquet"}}});
        ok(*s, "blueprint.new");
        ok(*s, "blueprint.set_text", {{"text", kInstrument}});
        ok(*s, "instrument.save", {{"id", "run42"}});
    }
    void add_points_programs(std::initializer_list<const char*> ids) {
        blueprint::Blueprint with_points = instrument_with_scene();
        const blueprint::Piece* points = PieceLibrary::builtin().find("points", 1);
        REQUIRE(points);
        for (const char* id : ids) {
            blueprint::Program program;
            program.id = id;
            program.panel = "world";
            program.piece = blueprint::PieceRef{points->name, points->version, points->hash, blueprint::PieceFrom::library};
            program.bind = {{"positions", "live:emb.act"}, {"values", "live:emb.val"}};
            with_points.programs.push_back(std::move(program));
        }
        ok(*s, "blueprint.set_text", {{"text", blueprint::to_toml(with_points)}});
    }
    void finish_reads() {
        while (s->has_command_jobs()) {
            s->queue().wait_for_work();
            s->queue().drain();
        }
    }
    // The answer after the reads of the panels end. A frame with a panel that still waits has another version.
    PageSnapshot snapshot(json args, CommandOrigin origin = CommandOrigin::ui) {
        s->publish_frame();
        finish_reads();
        return answer(std::move(args), origin);
    }
    PageSnapshot answer(json args, CommandOrigin origin = CommandOrigin::ui) {
        const json r = ok(*s, "page.snapshot", std::move(args), origin);
        PageSnapshotDecode d = page_snapshot_from_json(json::parse(r.dump()));
        REQUIRE_MESSAGE(d.ok(), d.why);
        return std::move(d.snapshot);
    }
};

TensorData f32_tensor(std::vector<std::int64_t> shape, const std::vector<float>& v) {
    std::vector<std::uint8_t> bytes(v.size() * 4);
    std::memcpy(bytes.data(), v.data(), bytes.size());
    TensorResult r = TensorData::from_bytes(DType::f32, std::move(shape), std::move(bytes));
    REQUIRE(r.error.ok());
    return r.tensor;
}

}  // namespace

TEST_CASE("page snapshot: UI audio keeps its description and leaves samples on the audio route") {
    TensorData clip = f32_tensor({2, 1}, {0.25f, -0.5f});
    clip.set_sample_rate_hz(16000);
    SlotData speech;
    speech.slot = "speech";
    speech.source = "live:voice";
    speech.step = 7;
    speech.snapshot_step = 8;
    speech.generation = 19;
    speech.tensor = clip;
    SlotData values;
    values.slot = "values";
    values.tensor = f32_tensor({2}, {1.25f, -2.0f});
    PanelData panel;
    panel.panel = "player";
    panel.primitive = blueprint::Primitive::ui;
    panel.slots = {speech, values};
    panel.sources = {{"live:voice", "speech", caliper::SourceState::ready, 7}};
    PageSnapshot snapshot;
    PageFrame& f = snapshot.frame.emplace();
    f.panels = {std::make_shared<const PanelData>(panel)};
    f.kept_values = {{"live:voice", 7, clip}, {"live:value", 7, values.tensor}};

    const json encoded = page_snapshot_json(snapshot);
    const auto& encoded_panel = encoded.at("frame").at("panels").at(0);
    CHECK_FALSE(encoded_panel.at("slots").at(0).contains("tensor"));
    CHECK(encoded.at("frame").at("kept_values").size() == 1);
    const auto& audio = encoded_panel.at("audio_sources").at("speech");
    CHECK(audio.at("source") == "live:voice");
    CHECK(audio.at("slot") == "speech");
    CHECK(audio.at("sample_rate") == 16000);
    CHECK(audio.at("channels") == 1);
    CHECK(audio.at("frames") == 2);
    CHECK(audio.at("duration_s").get<double>() == doctest::Approx(2.0 / 16000));
    CHECK(audio.at("step") == 7);
    CHECK(audio.at("generation") == 19);

    const auto decoded = page_snapshot_from_json(json::parse(encoded.dump()));
    REQUIRE_MESSAGE(decoded.ok(), decoded.why);
    REQUIRE(decoded.snapshot.frame);
    const PageFrame& frame = *decoded.snapshot.frame;
    REQUIRE(frame.audio_sources.count("player") == 1);
    REQUIRE(frame.audio_sources.at("player").count("speech") == 1);
    CHECK(panel_audio_source_json(frame.audio_sources.at("player").at("speech")) == audio);
    CHECK_FALSE(frame.panels.at(0)->slots.at(0).tensor.valid());
    CHECK(frame.panels.at(0)->sources.at(0).state == caliper::SourceState::ready);
    CHECK(frame.panels.at(0)->slots.at(1).tensor.element(0) == 1.25);
    CHECK(frame.kept_values.at(0).source == "live:value");
    CHECK(page_snapshot_json(decoded.snapshot) == encoded);
}

TEST_CASE("page snapshot: every part of a snapshot reads back to the same values") {
    PageSnapshot s;
    s.instrument = "run42";
    s.displayed = true;
    s.blueprint_version = "0123456789abcdef";
    s.frame_version = "fedcba9876543210";
    s.blueprint_text = "{\"caliper_blueprint\":4}";
    s.pieces = {{"glow", 2, "name = \"glow\"\nversion = 2\n", {{"draw.wgsl", "// draw\n"}, {"ui.luau", "-- ui\n"}}, {}},
                {"gone", 1, "", {}, Error("piece.not_found", "The workspace has no piece gone version 1.", "")}};
    PageFrame f;
    f.catalog_revision = 41;
    PanelData p;
    p.panel = "curves";
    p.primitive = blueprint::Primitive::series;
    SlotData y;
    y.slot = "y";
    y.tensor = f32_tensor({3}, {1.0f, 2.0f, 3.0f});
    p.slots = {y};
    f.panels = {std::make_shared<const PanelData>(p)};
    f.states = {{"level", 0.25}, {"label", "a"}};
    f.controls = {{"gain", 3}};
    PickFields pick;
    pick.entity = "net/points";
    pick.index = 7;
    pick.position = std::array<double, 3>{1.5, -2.0, 0.0};
    pick.value = 0.125;
    pick.program = "digit_bars";
    pick.item = 3;
    pick.program_fields = {{"digit", 3.0}, {"accuracy", 0.75}};
    pick.tensor_index = std::array<std::int64_t, 4>{3, -1, -1, -1};
    f.picks = {{"digits", pick}};
    f.run = "run-7";
    f.cursor = {40, 0, 90, false, true, 25.0};
    f.page_step = 30;
    // Two even runs and a lone step.
    f.kept_steps = {0, 10, 20, 30, 35, 40, 45, 1000};
    SnapshotResource r;
    r.kept = {"digit_bars/bars", 0, 40, 5, 256, 10, 4096, {{"value", "f32", 0}, {"label", "u32", 4}}};
    ResourceVersion v;
    v.step = 30;
    v.count = 2;
    v.stride = 8;
    v.elements = 4;
    v.serial = 12;
    v.bytes = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
    r.at = v;
    f.resources = {r, SnapshotResource{{"probe/img", 0, 0, 0, 1, 0, 0, {}}, std::nullopt}};
    f.kept_values = {{"loss", 30, f32_tensor({}, {0.5f})}};
    RunState rs;
    rs.attached = true;
    rs.script = "train.py";
    rs.control = false;
    rs.why_not = "The stream takes no control.";
    rs.state = "paused";
    rs.step = 40;
    RunParam lr;
    lr.name = "lr";
    lr.type = "number";
    lr.value = 0.01;
    lr.pending = 0.02;
    lr.min = 0.0;
    lr.max = 1.0;
    lr.log = true;
    lr.help = "Learning rate";
    RunParam mode;
    mode.name = "mode";
    mode.type = "choice";
    mode.value = "a";
    mode.choices = {"a", "b"};
    rs.params = {lr, mode};
    rs.actions = {{"save", "Save a checkpoint", false, true}};
    f.run_state = rs;
    f.progress = {{"state", "running"}, {"label", "Training"}, {"done", 3}, {"total", 10}};
    f.load_state = "paused";
    f.load_shaders = caliper::LoadUnits{1, 3};
    f.notices = {{"digits", {"run.eval", Error("run.not_attached", "No script is attached.", "run")}}};
    f.run_attachment = "train.py/17/42/1/2";
    s.frame = f;

    json encoded = page_snapshot_json(s);
    CHECK_FALSE(encoded["frame"]["run_state"].contains("script"));
    CHECK(encoded["frame"]["run_state"]["why_not"] == rs.why_not);
    // A response from an older host can still contain the script.
    encoded["frame"]["run_state"]["script"] = rs.script;
    const PageSnapshotDecode d = page_snapshot_from_json(json::parse(encoded.dump()));
    REQUIRE_MESSAGE(d.ok(), d.why);
    const PageSnapshot& b = d.snapshot;
    CHECK(b.instrument == s.instrument);
    CHECK(b.displayed);
    CHECK(b.blueprint_version == s.blueprint_version);
    CHECK(b.frame_version == s.frame_version);
    CHECK(b.blueprint_text == s.blueprint_text);
    REQUIRE(b.pieces.size() == 2);
    CHECK(b.pieces[0].files == s.pieces[0].files);
    CHECK(b.pieces[0].manifest == s.pieces[0].manifest);
    CHECK(b.pieces[0].error.ok());
    CHECK(b.pieces[1].error.code == "piece.not_found");
    REQUIRE(b.frame);
    const PageFrame& g = *b.frame;
    CHECK(g.catalog_revision == 41);
    REQUIRE(g.panels.size() == 1);
    CHECK(g.panels[0]->slots[0].tensor.element(2) == 3.0);
    CHECK(g.states == f.states);
    CHECK(g.controls == f.controls);
    REQUIRE(g.picks.count("digits") == 1);
    CHECK(pick_snapshot_json(g.picks.at("digits")) == pick_snapshot_json(pick));
    CHECK(g.picks.at("digits").program_fields == pick.program_fields);
    CHECK(g.run == "run-7");
    CHECK(g.cursor.step == 40);
    CHECK(g.cursor.latest == 90);
    CHECK_FALSE(g.cursor.live);
    CHECK(g.cursor.playing);
    CHECK(g.cursor.speed == 25.0);
    CHECK(g.page_step == std::optional<std::int64_t>(30));
    CHECK(g.kept_steps == f.kept_steps);
    REQUIRE(g.resources.size() == 2);
    CHECK(g.resources[0].kept.key == "digit_bars/bars");
    CHECK(g.resources[0].kept.fields.size() == 2);
    CHECK(g.resources[0].kept.fields[1].offset == 4);
    REQUIRE(g.resources[0].at);
    CHECK(g.resources[0].at->elements == std::optional<std::uint32_t>(4));
    CHECK(g.resources[0].at->serial == 12);
    CHECK(*g.resources[0].at->bytes == *v.bytes);
    CHECK_FALSE(g.resources[1].at);
    REQUIRE(g.kept_values.size() == 1);
    CHECK(g.kept_values[0].value.element(0) == 0.5);
    REQUIRE(g.run_state);
    CHECK(run_state_snapshot_json(*g.run_state) == run_state_snapshot_json(rs));
    CHECK(g.run_state->params[0].min == std::optional<double>(0.0));
    CHECK(g.run_state->script.empty());
    CHECK(g.run_state->why_not == rs.why_not);
    CHECK(g.run_attachment == "train.py/17/42/1/2");
    CHECK(g.progress == f.progress);
    CHECK(g.load_state == "paused");
    REQUIRE(g.load_shaders);
    CHECK(g.load_shaders->done == 1);
    CHECK(g.load_shaders->total == 3);
    REQUIRE(g.notices.count("digits") == 1);
    CHECK(g.notices.at("digits").command == "run.eval");
    CHECK(g.notices.at("digits").error.code == "run.not_attached");
    CHECK(g.notices.at("digits").error.where == "run");
}

TEST_CASE("page.snapshot gives the open instrument and leaves out the parts that the page has") {
    Fixture f("page_snapshot_parts");
    const PageSnapshot first = f.snapshot({{"instrument", "run42"}});
    CHECK(first.displayed);
    CHECK(first.instrument == "run42");
    CHECK(first.blueprint_version.size() == 16);
    CHECK(first.frame_version.size() == 16);
    REQUIRE(first.blueprint_text);
    REQUIRE(first.frame);
    const blueprint::ParseResult parsed = blueprint::from_snapshot_text(*first.blueprint_text);
    REQUIRE(parsed.ok());
    CHECK(parsed.blueprint.instrument.title == "Run 42");
    // Every panel's data with each slot's kind and binding, every line of the list.
    REQUIRE(first.frame->panels.size() == 2);
    const PanelData& curves = *first.frame->panels[0];
    CHECK(curves.panel == "curves");
    REQUIRE(curves.slots.size() == 3);
    CHECK(curves.slots[1].kind == SlotData::Kind::column);
    CHECK(curves.slots[2].binding == "metrics.accuracy");
    CHECK(curves.slots[2].index == 1);
    CHECK(curves.slots[2].values.size() == 10);
    CHECK(first.frame->states.at("level") == 0.5);
    CHECK_FALSE(first.frame->page_step);

    // The page has both parts: nothing comes back but the versions.
    const PageSnapshot same = f.snapshot({{"instrument", "run42"},
                                          {"known_blueprint", first.blueprint_version},
                                          {"known_frame", first.frame_version}});
    CHECK(same.blueprint_version == first.blueprint_version);
    CHECK(same.frame_version == first.frame_version);
    CHECK_FALSE(same.blueprint_text);
    CHECK_FALSE(same.frame);

    // A state changes: a new frame, the same blueprint.
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    const PageSnapshot moved = f.snapshot({{"instrument", "run42"},
                                           {"known_blueprint", first.blueprint_version},
                                           {"known_frame", first.frame_version}});
    CHECK(moved.blueprint_version == first.blueprint_version);
    CHECK(moved.frame_version != first.frame_version);
    CHECK_FALSE(moved.blueprint_text);
    REQUIRE(moved.frame);
    CHECK(moved.frame->states.at("level") == 0.75);
    REQUIRE(moved.frame->panels.size() == 2);

    // The page's own held cursor: the frame is read at that step, and the app's cursor stays.
    const PageSnapshot held = f.snapshot({{"instrument", "run42"}, {"known_blueprint", first.blueprint_version}, {"cursor_step", 5}});
    REQUIRE(held.frame);
    CHECK(held.frame->page_step == std::optional<std::int64_t>(5));
    REQUIRE(held.frame->shown.size() == held.frame->panels.size());
    CHECK(held.frame->shown.front()->data() == held.frame->panels.front());
    CHECK(held.frame_version != moved.frame_version);
    CHECK(ok(*f.s, "cursor.get")["cursor"]["live"] == true);

    // The blueprint changes: both parts are new.
    ok(*f.s, "panel.patch", {{"id", "rows"}, {"patch", {{"title", "Rows"}}}});
    const PageSnapshot edited = f.snapshot({{"instrument", "run42"},
                                            {"known_blueprint", first.blueprint_version},
                                            {"known_frame", moved.frame_version}});
    CHECK(edited.blueprint_version != first.blueprint_version);
    CHECK(edited.blueprint_text);
    CHECK(edited.frame);
}

TEST_CASE("a page waits only for visible panels without complete data") {
    PageFrame frame;
    auto data = std::make_shared<PanelData>();
    data->panel = "display";
    frame.shown = {std::make_shared<ShownPanel>(ShownPanel::loading("next", {})),
                   std::make_shared<ShownPanel>(ShownPanel::held(data, {}, {}, {}))};
    CHECK_FALSE(frame.waiting_for_sources({"display"}));
    CHECK(frame.waiting_for_sources({"next"}));
    CHECK(frame.waiting_for_sources({"next", "display"}));
}

TEST_CASE("page.snapshot keeps a piece refusal until its next reply or a new run") {
    Fixture f("page_snapshot_notice");
    const auto before = f.snapshot(json::object());
    f.s->note_page_command("rows", "run.pause", Error("run.not_attached", "No script is attached."));
    const auto refused = f.snapshot({{"known_frame", before.frame_version}});
    REQUIRE(refused.frame);
    CHECK(refused.frame->notices.at("rows").command == "run.pause");
    // A value that the piece writes in each draw ends only a refusal of the same command.
    f.s->note_page_command("rows", "state.set", {}, true);
    CHECK(f.snapshot(json::object()).frame->notices.at("rows").command == "run.pause");
    f.s->note_page_command("rows", "run.pause", {});
    const auto cleared = f.snapshot({{"known_frame", refused.frame_version}});
    REQUIRE(cleared.frame);
    CHECK(cleared.frame->notices.empty());
    CHECK_FALSE(refused.frame->notices.empty());
    f.s->note_page_command("rows", "run.pause", Error("run.not_attached", "No script is attached."));
    f.s->history().select_run("next");
    CHECK(f.snapshot(json::object()).frame->notices.empty());
}

TEST_CASE("page.snapshot keeps the displayed instrument while the Builder reads a staged draft") {
    Fixture f("page_snapshot_draft");
    const auto first = f.snapshot(json::object());
    const auto before = f.s->frame_snapshot();
    REQUIRE(before->editor.document);
    CHECK(before->editor.page == before->page);
    ok(*f.s, "blueprint.new", {{"title", "Draft"}, {"staged", true}});
    const auto draft = f.s->publish_frame();
    REQUIRE(draft->editor.document);
    REQUIRE(draft->editor.page);
    CHECK(draft->editor.document->blueprint.instrument.title == "Draft");
    CHECK(draft->editor.page->panels.empty());
    CHECK(draft->editor.page != draft->page);
    CHECK(f.snapshot(json::object()).blueprint_version == first.blueprint_version);
    CHECK(before->editor.document->blueprint.instrument.title == "Run 42");
}

TEST_CASE("a window file does not replace the document or its command notices") {
    Fixture f("page_snapshot_file");
    const auto first = f.snapshot(json::object());
    auto file = std::make_shared<const blueprint::Blueprint>();
    f.s->show_window_file(file);
    f.s->note_page_command("rows", "run.pause", Error("run.not_attached", "No script is attached."));
    f.s->queue().drain();
    const auto held = f.s->publish_frame();
    REQUIRE(held->file.frame);
    CHECK(held->file.frame->notices.empty());
    CHECK(held->page->notices.count("rows") == 1);
    CHECK(f.snapshot(json::object()).blueprint_version == first.blueprint_version);
    file.reset();
    CHECK_FALSE(f.s->publish_frame()->file.frame);
    CHECK(held->file.frame->panels.empty());
}

TEST_CASE("page.snapshot follows a publication until a change, a disconnect or session close") {
    Fixture f("page_snapshot_follow");
    const PageSnapshot first = f.snapshot({{"follow", true}});
    const auto wait = [&](const PageSnapshot& at) {
        auto result = invoke(*f.s, "page.snapshot", {{"follow", true}, {"known_frame", at.frame_version},
                                                    {"known_blueprint", at.blueprint_version}});
        REQUIRE(result.ok);
        REQUIRE(result.deferred);
        Error error;
        CHECK_FALSE(result.deferred->try_write(error));
        CHECK_FALSE(error);
        CHECK_FALSE(result.deferred->ready());
        return result;
    };

    const auto reader = wait(first);
    const auto dropped = wait(first);
    dropped.deferred->cancel();
    REQUIRE(dropped.deferred->ready());
    CHECK(command_result_to_json(dropped)["error"]["code"] == "command.shutdown");
    f.s->publish_frame();
    CHECK_FALSE(reader.deferred->ready());
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    const auto next = f.s->publish_frame();
    REQUIRE(reader.deferred->ready());
    const json answer = command_result_value(reader);
    CHECK(answer["frame_version"] == next->frame_version);
    CHECK(answer["frame"]["states"]["level"] == 0.75);
    CHECK_FALSE(answer.contains("blueprint"));

    const auto held = f.snapshot({{"cursor_step", 5}});
    const auto same = f.snapshot({{"cursor_step", 5}, {"known_frame", held.frame_version}, {"follow", true}});
    CHECK_FALSE(same.frame);
    const auto closing = wait(f.snapshot(json::object()));
    f.s.reset();
    REQUIRE(closing.deferred->ready());
    CHECK(command_result_to_json(closing)["error"]["code"] == "command.shutdown");
}

TEST_CASE("page.snapshot with known_completed answers after a command that changes nothing on the page") {
    Fixture f("page_snapshot_completed");
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    const PageSnapshot first = f.snapshot(json::object());
    CHECK(first.completed == f.s->queue().completed());
    const auto follow = [&](std::uint64_t known) {
        auto result = invoke(*f.s, "page.snapshot", {{"follow", true}, {"known_frame", first.frame_version},
                                                    {"known_blueprint", first.blueprint_version},
                                                    {"known_completed", known}});
        REQUIRE(result.deferred);
        return result;
    };
    const auto held = follow(first.completed);
    // A client that does not state its number waits for a change of the page.
    const auto plain = invoke(*f.s, "page.snapshot", {{"follow", true}, {"known_frame", first.frame_version},
                                                      {"known_blueprint", first.blueprint_version}});
    REQUIRE(plain.deferred);
    Error error;
    CHECK_FALSE(held.deferred->try_write(error));
    CHECK_FALSE(plain.deferred->try_write(error));
    // A read does not end the wait.
    ok(*f.s, "blueprint.get");
    f.s->publish_frame();
    CHECK_FALSE(held.deferred->ready());

    const auto same = f.s->frame_snapshot()->page;
    const auto result = invoke(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    CHECK(result.completed == first.completed + 1);
    CHECK_FALSE(held.deferred->ready());   // The frame that includes the command is not published yet.
    const auto next = f.s->publish_frame();
    CHECK(next->page == same);
    CHECK(next->completed >= result.completed);
    REQUIRE(held.deferred->ready());
    const auto answer = page_snapshot_from_json(command_result_value(held));
    REQUIRE_MESSAGE(answer.ok(), answer.why);
    CHECK(answer.snapshot.completed == result.completed);
    CHECK(answer.snapshot.displayed);
    CHECK(answer.snapshot.frame_version == first.frame_version);
    CHECK(answer.snapshot.blueprint_version == first.blueprint_version);
    CHECK_FALSE(answer.snapshot.frame);
    CHECK_FALSE(answer.snapshot.blueprint_text);
    CHECK_FALSE(plain.deferred->ready());

    // The next request states the old number when the command ended before it. It answers at once.
    const auto late = follow(first.completed);
    REQUIRE(late.deferred->ready());
    CHECK(command_result_value(late)["completed"] == result.completed);
    const auto waits = follow(result.completed);
    CHECK_FALSE(waits.deferred->try_write(error));
    // A change of the page answers both forms.
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.5}});
    f.s->publish_frame();
    REQUIRE(waits.deferred->ready());
    REQUIRE(plain.deferred->ready());
    CHECK(command_result_value(waits)["frame"]["states"]["level"] == 0.5);
}

TEST_CASE("page.snapshot keeps the blueprint version of a client whose instrument uses a workspace piece") {
    Fixture f("page_snapshot_piece_version");
    blueprint::Piece piece = *PieceLibrary::builtin().find("points", 1);
    piece.name = "own_points";
    piece.hash = programs::piece_hash(piece);
    const std::string folder = f.ws + "/pieces/own_points/1";
    write_text(folder + "/piece.toml", blueprint::piece_to_toml(piece));
    for (const auto& [name, text] : piece.files) write_text(folder + "/" + name, text);
    blueprint::Blueprint with_piece = instrument_with_scene();
    blueprint::Program program;
    program.id = "scene";
    program.panel = "world";
    program.piece = blueprint::PieceRef{piece.name, piece.version, piece.hash, blueprint::PieceFrom::workspace};
    program.bind = {{"positions", "live:emb.act"}, {"values", "live:emb.val"}};
    with_piece.programs.push_back(std::move(program));
    ok(*f.s, "blueprint.set_text", {{"text", blueprint::to_toml(with_piece)}});
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});

    PageTab tab;
    tab.id = tab.name = "run42";
    PageProject project{{tab}, "project", "", "", {}, {}};
    f.s->set_page_project(project);

    const PageSnapshot first = f.snapshot(json::object());
    REQUIRE(first.pieces.size() == 1);
    // The files of the piece are in the version that the client gets, and not in the version of the document.
    REQUIRE(first.blueprint_version != f.s->frame_snapshot()->blueprint->version);
    const auto follow = [&](const PageSnapshot& known) {
        auto held = invoke(*f.s, "page.snapshot", {{"follow", true}, {"known_frame", first.frame_version},
                                                   {"known_blueprint", first.blueprint_version},
                                                   {"known_completed", known.completed}, {"known_tabs", known.tabs_version}});
        REQUIRE(held.deferred);
        Error error;
        CHECK_FALSE(held.deferred->try_write(error));
        return held;
    };
    const auto answer = [&](const CommandResult& held) {
        f.s->publish_frame();
        REQUIRE(held.deferred->ready());
        PageSnapshotDecode next = page_snapshot_from_json(command_result_value(held));
        REQUIRE_MESSAGE(next.ok(), next.why);
        CHECK_FALSE(next.snapshot.frame);
        CHECK(next.snapshot.frame_version == first.frame_version);
        CHECK(next.snapshot.blueprint_version == first.blueprint_version);
        return std::move(next.snapshot);
    };
    const auto command = follow(first);
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    const PageSnapshot later = answer(command);
    CHECK(later.completed > first.completed);

    const auto tabs = follow(later);
    project.tabs[0].unread = true;
    f.s->set_page_project(project);
    const auto marked = answer(tabs).project;
    REQUIRE(marked);
    CHECK(*marked == project);
}

TEST_CASE("page.snapshot sends a replacement at the same step for a source used only in bound text") {
    Fixture f("page_snapshot_text");
    ok(*f.s, "blueprint.set_text", {{"text", std::string(kInstrument) + R"toml(
[[source]]
id = "live_scalar"
catalog = "live:metric.scalar"
[[panel]]
id = "summary"
primitive = "text"
options = { format = "Loss {loss:.2f}", fields = { loss = "live_scalar" } }
)toml"}});

    StepHistory& history = f.s->history();
    history.append("live:metric.scalar", 5, f32_tensor({1}, {1.75f}));
    const PageSnapshot first = f.snapshot(json::object());
    REQUIRE(first.frame);
    REQUIRE(first.frame->kept_values.size() == 1);
    CHECK(first.frame->kept_values[0].value.element(0) == 1.75);

    const auto follow = invoke(*f.s, "page.snapshot", {{"follow", true}, {"known_frame", first.frame_version}});
    REQUIRE(follow.deferred);
    Error error;
    CHECK_FALSE(follow.deferred->try_write(error));
    CHECK_FALSE(error);
    CHECK_FALSE(follow.deferred->ready());
    history.append("live:metric.scalar", 5, f32_tensor({1}, {0.25f}));
    const PageSnapshot changed = f.snapshot({{"known_blueprint", first.blueprint_version},
                                             {"known_frame", first.frame_version}});
    CHECK_FALSE(changed.blueprint_text);
    CHECK(changed.frame_version != first.frame_version);
    REQUIRE(changed.frame);
    REQUIRE(follow.deferred->ready());
    CHECK(command_result_value(follow)["frame_version"] == changed.frame_version);
    CHECK(changed.frame->cursor.step == first.frame->cursor.step);
    CHECK(changed.frame->kept_steps == first.frame->kept_steps);
    REQUIRE(changed.frame->kept_values.size() == 1);
    const SnapshotKeptValue& loss = changed.frame->kept_values[0];
    CHECK(loss.source == "live_scalar");
    CHECK(loss.step == 5);
    CHECK(loss.value.element(0) == 0.25);

    const PageSnapshot same = f.snapshot({{"known_frame", changed.frame_version}});
    CHECK(same.frame_version == changed.frame_version);
    CHECK_FALSE(same.frame);
}

TEST_CASE("page.snapshot reads the live edge while the app cursor stays held") {
    Fixture f("page_snapshot_cursor_modes");
    f.add_points_programs({"draw"});

    StepHistory& history = f.s->history();
    for (const std::int64_t step : {2, 5, 9}) {
        ResourceVersion v;
        v.step = step;
        v.count = 1;
        v.stride = 32;
        v.bytes = std::make_shared<const std::vector<std::uint8_t>>(v.stride, 0);
        history.append_resource("draw", "points", 3, {}, std::move(v));
    }
    ok(*f.s, "cursor.set", {{"step", 2}});

    const auto check_frame = [](const PageSnapshot& snap, std::int64_t resource_step, std::size_t samples) {
        REQUIRE(snap.frame);
        CHECK_FALSE(snap.frame->cursor.live);
        CHECK(snap.frame->cursor.step == 2);
        CHECK(snap.frame->cursor.latest == 9);
        REQUIRE(snap.frame->resources.size() == 1);
        REQUIRE(snap.frame->resources[0].at);
        CHECK(snap.frame->resources[0].at->step == resource_step);
        REQUIRE_FALSE(snap.frame->panels.empty());
        REQUIRE(snap.frame->panels[0]);
        REQUIRE(snap.frame->panels[0]->slots.size() == 3);
        CHECK(snap.frame->panels[0]->slots[2].values.size() == samples);
    };

    const PageSnapshot following = f.snapshot({{"instrument", "run42"}});
    check_frame(following, 2, 3);
    CHECK_FALSE(page_snapshot_json(following).at("frame").contains("page_step"));

    const PageSnapshot held = f.snapshot({{"instrument", "run42"}, {"cursor_step", 5},
                                          {"known_frame", following.frame_version}});
    check_frame(held, 5, 6);
    CHECK(held.frame->page_step == std::optional<std::int64_t>(5));
    CHECK_FALSE(held.frame->page_live);

    const PageSnapshot live = f.snapshot({{"instrument", "run42"}, {"cursor_step", nullptr},
                                          {"known_frame", held.frame_version}});
    check_frame(live, 9, 10);
    CHECK_FALSE(live.frame->page_step);
    CHECK(live.frame->page_live);
    CHECK(page_snapshot_json(live).at("frame").at("page_step").is_null());
    CHECK_FALSE(history.cursor().live);
    CHECK(history.cursor().step == 2);

    const PageSnapshot same = f.snapshot({{"instrument", "run42"}, {"cursor_step", nullptr},
                                          {"known_frame", live.frame_version}});
    CHECK_FALSE(same.frame);

    // One second of playback at three steps per second reaches the next retained step.
    // Repeated reads from other clients do not supply playback time.
    ok(*f.s, "cursor.set", {{"playing", true}, {"speed", 3}});
    const auto advanced = f.s->publish_frame(1.0);
    REQUIRE(advanced->page);
    CHECK(advanced->page->cursor.step == 5);
    CHECK(f.s->publish_frame() == advanced);
    const auto other = f.snapshot(json::object());
    REQUIRE(other.frame);
    CHECK(other.frame->cursor.step == 5);
    CHECK(history.cursor().step == 5);
}

TEST_CASE("page.snapshot sends an interior retained step change at a held cursor") {
    Fixture f("page_snapshot_retained_steps");
    f.add_points_programs({"anchors", "moving"});

    StepHistory& history = f.s->history();
    const auto publish = [&](const char* program, std::uint32_t keep, std::int64_t step) {
        ResourceVersion v;
        v.step = step;
        v.count = 1;
        v.stride = 32;
        v.bytes = std::make_shared<const std::vector<std::uint8_t>>(v.stride, 0);
        history.append_resource(program, "points", keep, {}, std::move(v));
    };
    publish("anchors", 2, 1);
    publish("moving", 1, 4);
    publish("anchors", 2, 10);

    const PageSnapshot first = f.snapshot({{"cursor_step", 1}});
    REQUIRE(first.frame);
    CHECK(first.frame->kept_steps == std::vector<std::int64_t>{1, 4, 10});
    REQUIRE(first.frame->resources.size() == 1);
    CHECK(first.frame->resources[0].kept.key == "anchors/points");
    REQUIRE(first.frame->resources[0].at);
    CHECK(first.frame->resources[0].at->step == 1);

    CHECK(first.frame->resource_frames.empty());
    const auto before = f.s->publish_frame()->page;
    const auto& kept = before->resource_frames.at("moving/points");
    REQUIRE(kept->size() == 1);
    CHECK(kept->front().step == 4);

    // The one-version ring replaces an interior step, beyond the page's held cursor.
    publish("moving", 1, 5);
    const auto after = f.s->publish_frame()->page;
    CHECK(kept->front().step == 4);
    CHECK(after->resource_frames.at("moving/points")->front().step == 5);
    CHECK(after->resource_frames.at("anchors/points") == before->resource_frames.at("anchors/points"));
    const PageSnapshot changed = f.snapshot({{"cursor_step", 1}, {"known_blueprint", first.blueprint_version},
                                             {"known_frame", first.frame_version}});
    CHECK(changed.frame_version != first.frame_version);
    CHECK_FALSE(changed.blueprint_text);
    REQUIRE(changed.frame);
    CHECK(changed.frame->kept_steps == std::vector<std::int64_t>{1, 5, 10});
    CHECK(changed.frame->page_step == std::optional<std::int64_t>(1));
    REQUIRE(changed.frame->resources.size() == 1);
    CHECK(changed.frame->resources[0].kept.key == "anchors/points");
    REQUIRE(changed.frame->resources[0].at);
    CHECK(changed.frame->resources[0].at->serial == first.frame->resources[0].at->serial);

    const PageSnapshot same = f.snapshot({{"cursor_step", 1}, {"known_blueprint", changed.blueprint_version},
                                          {"known_frame", changed.frame_version}});
    CHECK(same.frame_version == changed.frame_version);
    CHECK_FALSE(same.frame);
}

TEST_CASE("page.snapshot reads a saved instrument that is not open as panel.data does, and nothing beyond it") {
    Fixture f("page_snapshot_saved");
    ok(*f.s, "state.set", {{"id", "level"}, {"value", 0.75}});
    ok(*f.s, "blueprint.new", {{"title", "Other"}});
    const auto loading = f.snapshot({{"instrument", "run42"}});
    REQUIRE(loading.frame);
    REQUIRE_FALSE(loading.frame->panels.empty());
    CHECK(loading.frame->panels.front()->error.code == "resolve.busy");
    CHECK(loading.frame->waiting_for_sources({"curves"}));
    f.finish_reads();
    const PageSnapshot saved = f.snapshot({{"instrument", "run42"}, {"known_frame", loading.frame_version}});
    CHECK_FALSE(saved.displayed);
    CHECK(saved.instrument == "run42");
    REQUIRE(saved.blueprint_text);
    const blueprint::ParseResult parsed = blueprint::from_snapshot_text(*saved.blueprint_text);
    REQUIRE(parsed.ok());
    CHECK(parsed.blueprint.instrument.title == "Run 42");
    REQUIRE(saved.frame);
    const PageFrame& fr = *saved.frame;
    // Each panel's data is what panel.data gives for the same saved instrument.
    REQUIRE(fr.panels.size() == parsed.blueprint.panels.size());
    REQUIRE(fr.shown.size() == fr.panels.size());
    CHECK_FALSE(fr.waiting_for_sources({"curves", "rows"}));
    const auto known = f.snapshot({{"instrument", "run42"}, {"known_frame", saved.frame_version}, {"follow", true}});
    CHECK_FALSE(known.frame);
    for (std::size_t i = 0; i < fr.panels.size(); ++i) {
        const std::string& id = parsed.blueprint.panels[i].id;
        CAPTURE(id);
        const json pd = ok(*f.s, "panel.data", {{"instrument", "run42"}, {"panel", id}});
        const json mine = panel_data_result(parsed.blueprint, *fr.panels[i], fr.catalog_revision);
        CHECK(mine["error"] == pd["error"]);
        CHECK(mine["state"] == pd["state"]);
        CHECK(mine["data"] == pd["data"]);
    }
    // Nothing of the open instrument's session: no values, picks, cursor, kept steps, resources or run.
    CHECK(fr.states.empty());
    CHECK(fr.controls.empty());
    CHECK(fr.picks.empty());
    CHECK(fr.kept_steps.empty());
    CHECK(fr.resources.empty());
    CHECK(fr.kept_values.empty());
    CHECK_FALSE(fr.run_state);
    CHECK(fr.progress.is_null());
    CHECK(fr.notices.empty());
    CHECK(fr.run.empty());
    CHECK(fr.cursor.live);
    CHECK(fr.cursor.step == 0);
    // Known versions leave both parts out, as for the open instrument.
    const PageSnapshot same = f.snapshot({{"instrument", "run42"},
                                          {"known_blueprint", saved.blueprint_version},
                                          {"known_frame", saved.frame_version}});
    CHECK_FALSE(same.blueprint_text);
    CHECK_FALSE(same.frame);
    // An instrument that is not saved is refused as panel.data refuses it.
    CHECK(err(*f.s, "page.snapshot", {{"instrument", "absent"}}) == err(*f.s, "panel.data", {{"instrument", "absent"}, {"panel", "curves"}}));
    // A session with no blueprint open and none named.
    auto bare = open_session(fresh_dir("page_snapshot_none") + "/workspace");
    const json none = ok(*bare, "page.snapshot");
    CHECK(none["displayed"] == false);
    CHECK_FALSE(none.contains("frame"));
    CHECK_FALSE(none.contains("blueprint"));
}

namespace {

struct ScriptRun final : RunControl {
    RunState st;
    json progress;
    RunState state() override { return st; }
    json progress_state() override { return progress; }
    Error set_param(const std::string&, const json&) override { return {}; }
    Error run_action(const std::string&) override { return {}; }
    Error pause(RunPauseOp, std::int64_t) override { return {}; }
};

// A runner that lists its runs and does nothing else.
struct ListedRuns final : ModelRunner {
    std::vector<RunEntry> runs;
    std::vector<RunEntry> list() override { return runs; }
    Error start(const RunStartRequest&, RunEntry*) override { return {}; }
    Error fork(const RunForkRequest&, RunEntry*) override { return {}; }
    Error stop(const std::string&, double, RunEntry*) override { return {}; }
    Error logs(const std::string&, int, std::vector<std::string>*) override { return {}; }
    RunControl* control_of(const std::string&, Error*) override { return nullptr; }
    Error show_run(const std::string&) override { return {}; }
};

}  // namespace

TEST_CASE("page.snapshot gives the state of the run that the page's loading surfaces read") {
    Fixture f("page_snapshot_load");
    ok(*f.s, "blueprint.set_text", {{"text", std::string(kInstrument)}});
    // The attached run's state.
    ScriptRun run;
    run.st.attached = true;
    run.st.script = "train.py";
    run.st.state = "paused";
    f.s->set_run_control(&run);
    PageSnapshot snap = f.snapshot(json::object());
    REQUIRE(snap.frame);
    CHECK(snap.frame->load_state == "paused");
    CHECK_FALSE(snap.frame->load_shaders);
    // Without an attached run, the state of the only run in the runner's list, as the app's page reads it.
    run.st = RunState{};
    ListedRuns runner;
    RunEntry ended;
    ended.id = "train-1";
    ended.state = "finished";
    runner.runs = {ended};
    f.s->set_model_runner(&runner);
    snap = f.snapshot(json::object());
    REQUIRE(snap.frame);
    CHECK(snap.frame->load_state == "finished");
    // The shipped demo before its first run: only the app knows this state, and panel.data gives the text of the panel.
    runner.runs.clear();
    f.s->set_page_run_transition(Session::PageRunTransition::not_started);
    snap = f.snapshot(json::object());
    REQUIRE(snap.frame);
    CHECK(snap.frame->load_state == caliper::kRunNotStarted);
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    const json gate = ok(*f.s, "panel.data", {{"panel", "curves"}})["source_gate"];
    CHECK(gate["title"] == "Waiting for Data");
    CHECK(gate["detail"] == "Select Run, and the views fill with live data.");
    f.s->set_page_run_transition(Session::PageRunTransition::none);
    f.s->set_model_runner(nullptr);
    f.s->set_run_control(nullptr);
}

TEST_CASE("panel.data: a run of the app gives the text of its state when no script is attached, as after a detach") {
    Fixture f("panel_data_detached_run");
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    ScriptRun run;   // no script is attached
    ListedRuns runner;
    f.s->set_run_control(&run);
    f.s->set_model_runner(&runner);
    using Text = std::pair<std::string, std::string>;
    // The state of the line above the panels, and the text of a panel without data.
    const auto shown = [&] {
        const PageSnapshot snap = f.snapshot(json::object());
        REQUIRE(snap.frame);
        const json gate = ok(*f.s, "panel.data", {{"panel", "curves"}})["source_gate"];
        return std::pair{snap.frame->load_state, Text{gate["title"].get<std::string>(), gate["detail"].get<std::string>()}};
    };
    RunEntry entry;
    entry.id = "train-1";
    for (const char* state : {"starting", "running"}) {
        entry.state = state;
        runner.runs = {entry};
        CHECK(shown() == std::pair{std::string(state), Text{"Waiting for Data", "No data for the source loss yet."}});
    }
    const std::pair<std::string, Text> stopped[] = {
        {"paused", {"Run Paused", "Resume the run for more steps."}},
        {"finished", {"Run Finished", "Scrub the retained steps, or start a new run."}},
        {"exited", {"Run Ended", "Open a retained step, or start the run again."}},
    };
    for (const auto& [state, text] : stopped) {
        entry.state = state;
        runner.runs = {entry};
        CHECK(shown() == std::pair{state, text});
    }
    // A project with no run of the app: the shipped demo has its own control, and another script is started by the person.
    runner.runs.clear();
    CHECK(shown().second == Text{"Waiting for Data", "Run your script with Python, and Caliper App attaches to it."});
    f.s->set_page_run_transition(Session::PageRunTransition::not_started);
    CHECK(shown().second == Text{"Waiting for Data", "Select Run, and the views fill with live data."});
    f.s->set_page_run_transition(Session::PageRunTransition::none);
    f.s->set_model_runner(nullptr);
    f.s->set_run_control(nullptr);
}

TEST_CASE("page.snapshot keeps its version while a panel waits for its data, and changes it once when the data arrives") {
    // The test holds the read of the table, thus the read ends at a known place between two answers.
    std::vector<std::function<void()>> reads;
    bool hold = false;
    SessionOptions options;
    options.job_worker = [&](std::function<void()> run) {
        if (hold) reads.push_back(std::move(run));
        else run();
    };
    Fixture f("page_snapshot_read_order", std::move(options));
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    hold = true;
    const PageSnapshot waiting = f.answer(json::object());
    REQUIRE(waiting.frame);
    CHECK(waiting.frame->waiting_for_sources({"rows"}));
    CHECK(f.answer(json::object()).frame_version == waiting.frame_version);
    REQUIRE(reads.size() == 1);
    reads.front()();
    f.finish_reads();
    // A page that follows needs the new frame, because the table now has its rows.
    const PageSnapshot loaded = f.answer(json::object());
    REQUIRE(loaded.frame);
    CHECK_FALSE(loaded.frame->waiting_for_sources({"rows"}));
    CHECK(loaded.frame_version != waiting.frame_version);
    CHECK(f.answer(json::object()).frame_version == loaded.frame_version);
    CHECK(reads.size() == 1);
}

TEST_CASE("page.snapshot gives the run bar of the app window, and its readings only to the person's windows") {
    Fixture f("page_snapshot_readout");
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    ScriptRun run;
    run.st.attached = true;
    run.st.state = "running";
    run.st.step = 12;
    f.s->set_run_control(&run);
    const auto page = [&](CommandOrigin origin = CommandOrigin::ui) {
        PageSnapshot snapshot = f.snapshot(json::object(), origin);
        REQUIRE(snapshot.frame);
        return snapshot;
    };
    // A session without the app has no run bar.
    CHECK_FALSE(page().frame->readout);

    RunReadout bar;
    bar.state = "running";
    bar.step = 12;
    bar.rate = 41.7;
    bar.accuracy = RunSample{0.9375, 12};
    bar.loss = RunSample{0.25, 11};
    f.s->set_page_run_transition(Session::PageRunTransition::none, {}, bar);
    const PageSnapshot live = page();
    REQUIRE(live.frame->readout);
    CHECK(live.frame->readout->state == "running");
    CHECK(live.frame->readout->step == 12);
    CHECK(live.frame->readout->rate == 41.7);
    REQUIRE(live.frame->readout->accuracy);
    CHECK(live.frame->readout->accuracy->value == 0.9375);
    CHECK(live.frame->readout->accuracy->step == 12);
    REQUIRE(live.frame->readout->loss);
    CHECK(live.frame->readout->loss->value == 0.25);
    CHECK(live.frame->readout->loss->step == 11);
    CHECK(page().frame_version == live.frame_version);
    // A viewer link gives no new right. It has the state and the step in run_state too, and the rate says no more than
    // the steps that it gets.
    const PageSnapshot viewer = page(CommandOrigin::viewer);
    REQUIRE(viewer.frame->readout);
    CHECK(viewer.frame->readout->state == "running");
    CHECK(viewer.frame->readout->step == 12);
    CHECK(viewer.frame->readout->rate == 41.7);
    CHECK_FALSE(viewer.frame->readout->accuracy);
    CHECK_FALSE(viewer.frame->readout->loss);

    // Only a reading changes. A page that follows needs the new frame.
    bar.loss->value = 0.125;
    f.s->set_page_run_transition(Session::PageRunTransition::none, {}, bar);
    const PageSnapshot next = page();
    CHECK(next.frame_version != live.frame_version);
    CHECK(next.frame->readout->loss->value == 0.125);

    // The network thread keeps a newer step, and a page asks before the app gives the next readout.
    f.s->history().append("live:loss", 15, f32_tensor({1}, {0.125f}));
    const PageSnapshot newer = page();
    CHECK(newer.frame->cursor.latest == 15);
    CHECK(newer.frame->readout->step == 15);
    CHECK(f.s->publish_frame()->page->readout->step == 15);
    // The report of a step can come before its data.
    bar.step = 16;
    f.s->set_page_run_transition(Session::PageRunTransition::none, {}, bar);
    CHECK(page().frame->readout->step == 16);

    // The run is over. Its last readings stay.
    run.st.state = bar.state = "finished";
    run.st.step = bar.step = 400;
    bar.rate.reset();
    f.s->set_page_run_transition(Session::PageRunTransition::none, {}, bar);
    const PageSnapshot finished = page();
    CHECK(finished.frame->load_state == "finished");
    CHECK(finished.frame->readout->state == "finished");
    CHECK(finished.frame->readout->step == 400);
    CHECK_FALSE(finished.frame->readout->rate);
    CHECK(finished.frame->readout->accuracy->value == 0.9375);
    f.s->set_page_run_transition(Session::PageRunTransition::none);
    CHECK_FALSE(page().frame->readout);
    // A run that starts has no step, also while the history still holds the run before it.
    f.s->set_page_run_transition(Session::PageRunTransition::starting, {}, RunReadout{"starting"});
    CHECK_FALSE(page().frame->readout->step);
    f.s->set_run_control(nullptr);
}

TEST_CASE("page.snapshot and panel.data give why the awaited run failed, and no line of its output") {
    Fixture f("page_snapshot_failure");
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    ScriptRun run;
    ListedRuns runner;
    f.s->set_run_control(&run);
    f.s->set_model_runner(&runner);
    const auto load = [&] {
        const PageSnapshot snap = f.snapshot(json::object());
        REQUIRE(snap.frame);
        CHECK(page_snapshot_json(snap).dump().find("private line") == std::string::npos);
        return std::pair{snap.frame->load_state, snap.frame->load_reason};
    };
    const auto gate = [&] {
        const json reply = ok(*f.s, "panel.data", {{"panel", "curves"}});
        CHECK(reply.dump().find("private line") == std::string::npos);
        return std::pair{reply["source_gate"]["title"].get<std::string>(), reply["source_gate"]["detail"].get<std::string>()};
    };
    // The only run of the list failed before the app attached to it.
    RunEntry failed;
    failed.id = "train-1";
    failed.state = "failed";
    failed.exit_code = 3;
    failed.exit_failure = "The script ended with exit code 3";
    failed.last_line = "private line";
    runner.runs = {failed};
    const std::string why = "The script ended with exit code 3. The output is in runs/train-1/output.log.";
    CHECK(load() == std::pair<std::string, std::string>{"failed", why});
    CHECK(gate() == std::pair<std::string, std::string>{"Run Failed", why});

    // The run that a press of the page asked for. Its end with no error is not a failure.
    runner.runs.clear();
    f.s->set_page_run_transition(Session::PageRunTransition::failed, why);
    CHECK(load() == std::pair<std::string, std::string>{"restart_failed", why});
    CHECK(gate() == std::pair<std::string, std::string>{"Run Failed", why});
    f.s->set_page_run_transition(Session::PageRunTransition::failed);
    CHECK(load() == std::pair<std::string, std::string>{"restart_failed", ""});
    CHECK(gate().first == "Run Ended");
    f.s->set_page_run_transition(Session::PageRunTransition::none);
    f.s->set_model_runner(nullptr);
    f.s->set_run_control(nullptr);
}

TEST_CASE("panel.data with a known version answers again when the run that the panel waits for starts or fails") {
    Fixture f("panel_data_known_run");
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    ListedRuns runner;
    f.s->set_model_runner(&runner);
    json last = ok(*f.s, "panel.data", {{"panel", "curves"}});
    const auto next = [&] {
        last = ok(*f.s, "panel.data", {{"panel", "curves"}, {"known", last["version"]}});
        return last["unchanged"] == false;
    };
    CHECK_FALSE(next());
    f.s->set_page_run_transition(Session::PageRunTransition::not_started);
    REQUIRE(next());
    CHECK(last["source_gate"]["detail"] == "Select Run, and the views fill with live data.");
    CHECK_FALSE(next());
    f.s->set_page_run_transition(Session::PageRunTransition::failed, "The run did not start.");
    REQUIRE(next());
    CHECK(last["source_gate"]["title"] == "Run Failed");
    CHECK_FALSE(next());
    // The state stays the same, and only the reason differs.
    f.s->set_page_run_transition(Session::PageRunTransition::failed, "Caliper App did not attach to the run.");
    REQUIRE(next());
    CHECK(last["source_gate"]["detail"] == "Caliper App did not attach to the run.");
    f.s->set_page_run_transition(Session::PageRunTransition::none);
    f.s->set_model_runner(nullptr);
}

TEST_CASE("page.snapshot: an attached script that ended without a last message has the state of the runner's list") {
    Fixture f("page_snapshot_attached_end");
    ok(*f.s, "blueprint.set_text", {{"text", live_instrument()}});
    ScriptRun run;
    run.st.attached = true;
    run.st.state = "running";   // the last state that the script sent
    ListedRuns runner;
    RunEntry entry;
    entry.id = "train-1";
    entry.attached = true;
    entry.state = "running";
    f.s->set_run_control(&run);
    f.s->set_model_runner(&runner);
    const auto load = [&] {
        runner.runs = {entry};
        const PageSnapshot snap = f.snapshot(json::object());
        REQUIRE(snap.frame);
        return std::pair{snap.frame->load_state, snap.frame->load_reason};
    };
    const auto title = [&] { return ok(*f.s, "panel.data", {{"panel", "curves"}})["source_gate"]["title"]; };
    CHECK(load() == std::pair<std::string, std::string>{"running", ""});
    CHECK(title() == "Waiting for Data");
    entry.exit_code = 0;
    entry.state = "exited";
    CHECK(load() == std::pair<std::string, std::string>{"exited", ""});
    CHECK(title() == "Run Ended");
    entry.exit_code = 3;
    entry.exit_failure = "The script ended with exit code 3";
    entry.state = "failed";
    CHECK(load() == std::pair<std::string, std::string>{
        "failed", "The script ended with exit code 3. The output is in runs/train-1/output.log."});
    CHECK(title() == "Run Failed");
    // The script reported its end itself, and that state stands.
    run.st.state = "finished";
    CHECK(load() == std::pair<std::string, std::string>{"finished", ""});
    f.s->set_model_runner(nullptr);
    f.s->set_run_control(nullptr);
}

TEST_CASE("page.snapshot: the reason of a failed run travels as text, and a frame of an earlier app has none") {
    PageSnapshot snap;
    snap.frame.emplace();
    snap.frame->load_state = "failed";
    snap.frame->load_reason = "The run did not start.";
    json sent = page_snapshot_json(snap);
    CHECK(sent["frame"]["load"]["reason"] == "The run did not start.");
    CHECK(page_snapshot_from_json(sent).snapshot.frame->load_reason == "The run did not start.");
    sent["frame"]["load"].erase("reason");
    const PageSnapshotDecode earlier = page_snapshot_from_json(sent);
    REQUIRE(earlier.ok());
    CHECK(earlier.snapshot.frame->load_reason.empty());
}

TEST_CASE("the frame version follows the visible run state and progress independently") {
    ScriptRun run;
    Fixture f("page_snapshot_progress");
    run.st.attached = true;
    run.st.state = "running";
    run.st.step = 1;
    run.progress = {{"done", 0}};
    f.s->set_run_control(&run);
    const auto first = f.snapshot(json::object());
    REQUIRE(first.frame);
    run.st.script = "private.py";
    CHECK_FALSE(f.snapshot({{"known_frame", first.frame_version}}).frame);

    run.progress["done"] = 1;
    const auto progress = f.snapshot({{"known_frame", first.frame_version}});
    REQUIRE(progress.frame);
    CHECK(progress.frame->progress == run.progress);
    CHECK_FALSE(f.snapshot({{"known_frame", progress.frame_version}}).frame);

    run.st.step = 2;
    const auto step = f.snapshot({{"known_frame", progress.frame_version}});
    REQUIRE(step.frame);
    REQUIRE(step.frame->run_state);
    CHECK(step.frame->run_state->step == 2);
    f.s->set_run_control(nullptr);
}

TEST_CASE("page.snapshot carries only the run parameters and actions that the blueprint's controls bind") {
    Fixture f("page_snapshot_run");
    ok(*f.s, "blueprint.set_text", {{"text", std::string(kInstrument) + R"toml(
[[control]]
id = "lr_ctl"
kind = "slider"
bind = "param:lr"
options = { min = 0.0, max = 1.0, value = 0.1 }
[[control]]
id = "save_btn"
kind = "button"
bind = "action:save"
)toml"}});
    ScriptRun run;
    run.st.attached = true;
    run.st.control = true;
    run.st.script = "train.py";
    run.st.state = "running";
    RunParam lr, momentum;
    lr.name = "lr";
    lr.type = "number";
    lr.value = 0.1;
    momentum.name = "momentum";
    momentum.type = "number";
    momentum.value = 0.9;
    run.st.params = {lr, momentum};
    run.st.actions = {{"save", "Save a checkpoint", false, false}, {"reset", "Reset the weights", false, false}};
    f.s->set_run_control(&run);
    const PageSnapshot snap = f.snapshot(json::object());
    f.s->set_run_control(nullptr);
    REQUIRE(snap.frame);
    REQUIRE(snap.frame->run_state);
    const RunState& st = *snap.frame->run_state;
    CHECK(st.attached);
    CHECK(st.state == "running");
    REQUIRE(st.params.size() == 1);
    CHECK(st.params[0].name == "lr");
    REQUIRE(st.actions.size() == 1);
    CHECK(st.actions[0].name == "save");
}

namespace {

struct AttachedRun final : RunControl {
    RunState st;
    std::string attachment = "train.py/17/42/1/2";
    RunState state() override { return st; }
    Error set_param(const std::string&, const json&) override { return {}; }
    Error run_action(const std::string&) override { return {}; }
    Error pause(RunPauseOp, std::int64_t) override { return {}; }
    std::string control_session() const override { return attachment; }
};

}  // namespace

// A control of the person's browser window sends the attachment that it showed, and shows why it
// cannot act as the app window does (PageFrame::run_attachment). A viewer gets neither, because both
// are the host's: the attachment names the script's process.
TEST_CASE("page.snapshot gives the run's attachment and refusal reason to the person's windows only") {
    Fixture f("page_snapshot_attachment");
    AttachedRun run;
    run.st.attached = true;
    run.st.state = "running";
    run.st.why_not = "The script announced no control.";
    f.s->set_run_control(&run);
    const PageSnapshot person = f.snapshot(json::object());
    REQUIRE(person.frame);
    CHECK(person.frame->run_attachment == run.attachment);
    REQUIRE(person.frame->run_state);
    CHECK(person.frame->run_state->why_not == run.st.why_not);

    const json raw = ok(*f.s, "page.snapshot", json::object(), CommandOrigin::viewer);
    const PageSnapshotDecode viewer = page_snapshot_from_json(json::parse(raw.dump()));
    REQUIRE_MESSAGE(viewer.ok(), viewer.why);
    REQUIRE(viewer.snapshot.frame);
    CHECK(viewer.snapshot.frame->run_attachment.empty());
    REQUIRE(viewer.snapshot.frame->run_state);
    CHECK(viewer.snapshot.frame->run_state->why_not.empty());

    // A new attachment is a new frame, though the run state is the same.
    run.attachment = "train.py/17/43/1/2";
    const PageSnapshot next = f.snapshot({{"known_frame", person.frame_version}});
    REQUIRE(next.frame);
    CHECK(next.frame->run_attachment == run.attachment);
    f.s->set_run_control(nullptr);
}

TEST_CASE("page.snapshot carries only the published resources of approved draw and UI programs") {
    namespace bp = caliper_builder::blueprint;
    bp::Piece producer;
    producer.name = "scores";
    bp::Resource score;
    score.id = "score";
    score.layout.element = "f32";
    score.count = 1;
    producer.resources = {score};
    producer.derive.emplace();
    producer.derive->passes.push_back({"run", {1, 1, 1}, {"score"}});
    producer.files["derive.wgsl"] = "@compute @workgroup_size(1) fn run() { score[0] = 0.5; }";
    producer.hash = programs::piece_hash(producer);

    bp::Piece ui = producer;
    ui.name = "scores_ui";
    ui.ui = bp::Ui{4.0};
    ui.files["ui.luau"] =
        "return { draw = function(_ctx: UiContext)\n"
        "    local name = 'dynamic_source' .. '/score'\n"
        "    ui.text(tostring(sources.resource(name)))\n"
        "    ui.text(tostring(sources.resource('external')))\n"
        "end }";
    ui.hash = programs::piece_hash(ui);

    const auto& library = PieceLibrary::builtin();
    const bp::Piece* points = library.find("points", 1);
    REQUIRE(points);
    bp::Piece draw = *points;
    draw.name = "linked_points";
    bp::PieceInput input;
    input.name = "external";
    input.kind = bp::InputKind::buffer;
    input.layout = score.layout;
    draw.inputs.push_back(input);
    draw.hash = programs::piece_hash(draw);

    bp::Blueprint blueprint;
    blueprint.version = 4;
    blueprint.provenance.foreign = true;
    blueprint.pieces = {ui, draw, producer};
    for (const auto& [id, primitive] : {std::pair{"inspector", bp::Primitive::ui}, std::pair{"world", bp::Primitive::scene}}) {
        bp::Panel panel;
        panel.id = id;
        panel.primitive = primitive;
        blueprint.panels.push_back(std::move(panel));
    }
    auto add = [&](const std::string& id, const bp::Piece& piece, bp::PieceFrom from = bp::PieceFrom::inline_piece) {
        bp::Program program;
        program.id = id;
        program.piece = bp::PieceRef{piece.name, piece.version, piece.hash, from};
        blueprint.programs.push_back(std::move(program));
        return &blueprint.programs.back();
    };
    add("ui_source", producer, bp::PieceFrom::workspace);
    add("scene_source", producer);
    add("dynamic_source", producer);
    add("unreviewed", producer);
    bp::Program* inspector = add("inspector", ui);
    inspector->panel = "inspector";
    inspector->bind["external"] = "program:ui_source/score";
    bp::Program* scene = add("scene", draw);
    scene->panel = "world";
    scene->bind = {{"positions", "live:emb.act"}, {"values", "live:emb.val"}, {"external", "program:scene_source/score"}};

    const std::string ws = fresh_dir("page-snapshot-resource-reach") + "/workspace";
    auto s = open_session(ws);
    const std::string piece_path = ws + "/pieces/scores/1";
    write_text(piece_path + "/piece.toml", bp::piece_to_toml(producer));
    write_text(piece_path + "/derive.wgsl", producer.files.at("derive.wgsl"));
    write_text(ws + "/foreign.blueprint.toml", bp::to_toml(blueprint));
    ok(*s, "blueprint.open", {{"path", "foreign.blueprint.toml"}});

    auto publish = [&](const char* program, const char* resource, std::int64_t step, std::uint32_t stride = 4) {
        ResourceVersion v;
        v.step = step;
        v.count = 1;
        v.stride = stride;
        v.bytes = std::make_shared<const std::vector<std::uint8_t>>(stride, 1);
        s->history().append_resource(program, resource, 0, {}, std::move(v));
    };
    publish("scene", "points", 3, 32);
    publish("scene", "points", 5, 32);
    publish("scene_source", "score", 3);
    publish("inspector", "score", 3);
    publish("ui_source", "score", 3);
    publish("dynamic_source", "score", 3);
    publish("unreviewed", "score", 3);
    publish("inspector", "undeclared", 3);
    auto read = [&](json args) {
        return ok(*s, "page.snapshot", std::move(args), CommandOrigin::viewer);
    };
    auto keys = [](const json& snapshot) {
        std::vector<std::string> out;
        for (const json& resource : snapshot.at("frame").at("resources")) out.push_back(resource.at("key").get<std::string>());
        return out;
    };

    CHECK(keys(read({{"cursor_step", 3}})).empty());
    for (const bp::Program& program : blueprint.programs) {
        if (program.id != "inspector" && program.id != "unreviewed")
            REQUIRE(s->approve_foreign_piece(bp::program_target(program), program.piece->hash).ok());
    }
    CHECK(keys(read({{"cursor_step", 3}})) == std::vector<std::string>{"scene/points", "scene_source/score"});
    REQUIRE(s->approve_foreign_piece("program:inspector", ui.hash).ok());

    const json approved = read({{"cursor_step", 3}});
    REQUIRE(keys(approved) == std::vector<std::string>{"dynamic_source/score", "inspector/score", "scene/points",
                                                       "scene_source/score", "ui_source/score"});
    CHECK(approved.at("frame").at("resources").at(2).at("at").at("step") == 3);
    const json known = {{"cursor_step", 3}, {"known_frame", approved.at("frame_version")},
                        {"known_blueprint", approved.at("blueprint_version")}};
    publish("unreviewed", "score", 3);
    CHECK_FALSE(read(known).contains("frame"));

    // A workspace version can fail verification while the retained data and pin stay in place.
    write_text(piece_path + "/derive.wgsl", "// Changed after review.\n");
    const json refused = read(known);
    CHECK(refused.at("frame_version") != approved.at("frame_version"));
    CHECK(keys(refused) == std::vector<std::string>{"dynamic_source/score", "inspector/score", "scene/points",
                                                   "scene_source/score"});
}

TEST_CASE("page.snapshot versions distinguish workspaces with the same run and instrument") {
    Fixture first("page_snapshot_workspace_first");
    Fixture second("page_snapshot_workspace_second");
    first.s->history().select_run("same-run");
    second.s->history().select_run("same-run");

    const auto before = first.snapshot(json::object());
    REQUIRE(before.frame);
    CHECK(before.instrument == "run42");
    CHECK(before.frame->run == "same-run");
    CHECK_FALSE(before.frame->workspace_generation.empty());

    // Save writes a copy. Open selects it for the unpinned snapshot.
    ok(*first.s, "instrument.save", {{"id", "other"}});
    ok(*first.s, "instrument.open", {{"id", "other"}});
    const auto tab = first.snapshot(json::object());
    REQUIRE(tab.frame);
    CHECK(tab.displayed);
    CHECK(tab.instrument == "other");
    CHECK(tab.frame->run == before.frame->run);
    CHECK(tab.frame->workspace_generation == before.frame->workspace_generation);

    const auto replacement = second.snapshot({{"known_blueprint", before.blueprint_version},
                                              {"known_frame", before.frame_version}});
    REQUIRE(replacement.frame);
    CHECK(replacement.instrument == before.instrument);
    CHECK(replacement.frame->run == before.frame->run);
    CHECK(replacement.blueprint_version == before.blueprint_version);
    CHECK(replacement.frame_version != before.frame_version);
    CHECK(replacement.frame->workspace_generation != before.frame->workspace_generation);

    auto older = page_snapshot_json(before);
    older["frame"].erase("workspace_generation");
    const auto decoded = page_snapshot_from_json(older);
    REQUIRE_MESSAGE(decoded.ok(), decoded.why);
    REQUIRE(decoded.snapshot.frame);
    CHECK(decoded.snapshot.frame->workspace_generation.empty());
}

TEST_CASE("the published annotation keeps the newest evaluation beside the held step") {
    Fixture f("page_snapshot_annotation");
    ok(*f.s, "source.add", {{"id", "metric"}, {"catalog", "live:metric.loss"}});
    ok(*f.s, "source.add", {{"id", "score"}, {"catalog", "live:eval.score"}});
    ok(*f.s, "source.add", {{"id", "recorded"}, {"catalog", "live:eval.score"}, {"history", 2}});
    ok(*f.s, "annotation.set",
       {{"panel", "curves"}, {"annotation", {{"id", "floor"}, {"kind", "threshold"}, {"axis", "x"}, {"value", 0.5},
                                          {"text", "Now {now:.0f}  Then {then:.0f}"},
                                          {"fields", {{"now", "score"}, {"then", "recorded"}}}}}});
    auto& history = f.s->history();
    history.append_view("live:metric.loss", 10, f32_tensor({1}, {0.5f}));
    history.append_view("live:eval.score", 10, f32_tensor({1}, {1.0f}));
    CursorState hold;
    hold.live = false;
    hold.step = 10;
    REQUIRE(history.set_cursor(hold).step == 10);
    history.append_view("live:metric.loss", 20, f32_tensor({1}, {0.25f}));
    history.append_view("live:eval.score", 20, f32_tensor({1}, {2.0f}));
    const auto page = f.snapshot(json::object());
    REQUIRE(page.frame);
    CHECK(page.frame->cursor.step == 10);
    std::map<std::string, double> displayed;
    for (const auto& field : page.frame->kept_values) displayed[field.source] = field.value.element(0);
    CHECK(displayed == std::map<std::string, double>{{"recorded", 1.0}, {"score", 2.0}});
}

TEST_CASE("page.snapshot reads the ink that it wrote, and refuses another form of it") {
    PageSnapshot sent;
    sent.ink_version = "0123456789abcdef";
    PageInk ink;
    ink.panel = "draw_pad";
    ink.pixels.assign(784, 0.0f);
    ink.pixels[14 * 28 + 3] = 0.625f;
    ink.writable = ink.missing = true;
    ink.taken["w1"] = {4, 17, true};
    sent.ink = std::make_shared<const PageInk>(ink);
    const json encoded = json::parse(page_snapshot_json(sent).dump());
    const auto got = page_snapshot_from_json(encoded);
    REQUIRE_MESSAGE(got.ok(), got.why);
    CHECK(got.snapshot.ink_version == sent.ink_version);
    REQUIRE(got.snapshot.ink);
    CHECK(got.snapshot.ink->panel == ink.panel);
    CHECK(got.snapshot.ink->pixels == ink.pixels);
    CHECK(got.snapshot.ink->writable);
    CHECK(got.snapshot.ink->missing);
    CHECK_FALSE(got.snapshot.ink->updating);
    CHECK_FALSE(got.snapshot.ink->connected);
    CHECK(got.snapshot.ink->taken == ink.taken);

    const auto refused = [&](const char* field, json value) {
        json changed = encoded;
        changed["ink"][field] = std::move(value);
        return page_snapshot_from_json(changed).why;
    };
    CHECK(refused("pixels", tensor_snapshot_json(f32_tensor({2}, {0, 1}))).find("ink.pixels") != std::string::npos);
    for (const float value : {-0.5f, 1.5f, std::numeric_limits<float>::quiet_NaN()}) {
        std::vector<float> cells(784, 0.0f);
        cells.back() = value;
        CHECK(refused("pixels", tensor_snapshot_json(f32_tensor({28, 28}, cells))).find("ink.pixels") != std::string::npos);
    }
    CHECK(refused("taken", {{"w1", 3}}).find("ink.taken.w1") != std::string::npos);
    CHECK(refused("writable", "yes").find("ink.writable") != std::string::npos);
}

namespace {

// The newest value of each live source, as the live catalog serves it.
struct LiveValues final : CatalogDataSource {
    std::map<std::string, TensorData> newest;
    std::int64_t step = 0;
    std::uint64_t changes = 0;
    std::uint64_t generation(const std::string& id) override { return newest.count(id) ? changes : 0; }
    ServedData read(const std::string& id, const ServedRequest&) override {
        ServedData out;
        const auto it = newest.find(id);
        if (it == newest.end()) {
            out.error = Error("resolve.unavailable", "No data yet.");
            return out;
        }
        out.generation = changes;
        out.tensor = it->second;
        out.step = step;
        return out;
    }
};

}  // namespace

TEST_CASE("a frame goes over no kept step without new data, and over the new one at a new step") {
    // A series with a window, and rows of a probe with a window from which a slice takes one row.
    const std::string windows = R"toml(caliper_blueprint = 4
[instrument]
title = "Windows"
[[source]]
id = "loss"
catalog = "live:loss"
history = 65536
[[source]]
id = "loss_history"
from = "loss"
transform = [{ op = "window" }]
[[source]]
id = "probe"
catalog = "live:probe"
history = 65536
[[source]]
id = "trajectory"
from = "probe"
transform = [{ op = "window" }, { op = "slice", axis = 1, index = 1 }]
)toml" + panel_text("loss_chart", "histogram", "values = \"loss_history\"") +
        panel_text("probe_chart", "histogram", "values = \"trajectory\"");
    for (const std::int64_t n : {1000, 65535}) {
        CAPTURE(n);
        Fixture f("page_read_" + std::to_string(n));
        ok(*f.s, "blueprint.new");
        ok(*f.s, "blueprint.set_text", {{"text", windows}});
        const auto live = std::make_shared<LiveValues>();
        REQUIRE(f.s->data_sources().set(CatalogKind::live, live));
        StepHistory& history = f.s->history();
        const auto put = [&](std::int64_t step) {
            const float v = static_cast<float>(step);
            live->newest["live:loss"] = f32_tensor({1}, {v});
            live->newest["live:probe"] = f32_tensor({2, 2}, {-1, -2, v, v + 0.5f});
            live->step = step;
            ++live->changes;
            for (const auto& [id, value] : live->newest) history.append_view(id, step, value);
        };
        // The frame, and the kept steps that the session went over to make it.
        const auto frame = [&] {
            const std::uint64_t before = history.visited_steps();
            const auto page = f.s->publish_frame()->page;
            REQUIRE(page);
            for (const auto& panel : page->panels) REQUIRE_MESSAGE(panel->error.ok(), panel->error.message);
            return std::make_pair(page, history.visited_steps() - before);
        };
        for (std::int64_t i = 0; i < n; ++i) put(i);
        const auto first = frame().first;
        const TensorData loss = first->panels[0]->slots.at(0).tensor;
        const TensorData probe = first->panels[1]->slots.at(0).tensor;
        REQUIRE(loss.shape() == std::vector<std::int64_t>{n, 1});
        REQUIRE(probe.shape() == std::vector<std::int64_t>{n, 2});

        const auto [same, idle] = frame();
        CHECK(same == first);
        CHECK(idle == 0);

        // The list has the new step from two sources, and each window has it once. This frame also moves the rows and the
        // list to blocks with free space.
        put(n);
        const auto [second, moved] = frame();
        CHECK(moved == 4);
        CHECK(second != first);
        // The next step goes into that space, and the one after the largest history replaces the oldest step.
        put(n + 1);
        const auto [third, added] = frame();
        CHECK(added == 4);
        const std::int64_t kept = std::min<std::int64_t>(n + 2, 65536);
        CHECK(third->kept_steps.size() == static_cast<std::size_t>(kept));
        CHECK(third->kept_steps.back() == n + 1);
        for (std::size_t i = 0; i < 2; ++i) {
            const TensorData& before = second->panels[i]->slots.at(0).tensor;
            const TensorData& now = third->panels[i]->slots.at(0).tensor;
            CHECK(now.shape().front() == kept);
            CHECK(now.element(now.numel() - 1) == static_cast<double>(n + 1) + (i ? 0.5 : 0));
            CHECK(now.data() + now.nbytes() == before.data() + before.nbytes() + now.nbytes() / static_cast<std::uint64_t>(kept));
            CHECK(now.storage_owner() != before.storage_owner());
        }

        // The newest step again with another loss. The read of the list and the window of the loss go over it, the list
        // stays the same one, and the pages of before keep their rows.
        const std::uint64_t version = third->kept_steps.version();
        const double last = third->panels[0]->slots.at(0).tensor.element(static_cast<std::uint64_t>(kept - 1));
        live->newest["live:loss"] = f32_tensor({1}, {-7});
        ++live->changes;
        history.append_view("live:loss", n + 1, live->newest["live:loss"]);
        const auto [replaced, again] = frame();
        CHECK(again == 3);
        CHECK(replaced->kept_steps.version() == version);
        CHECK(replaced->panels[0]->slots.at(0).tensor.element(static_cast<std::uint64_t>(kept - 1)) == -7);
        CHECK(third->panels[0]->slots.at(0).tensor.element(static_cast<std::uint64_t>(kept - 1)) == last);
        CHECK(loss.element(static_cast<std::uint64_t>(n - 1)) == static_cast<double>(n - 1));
        CHECK(probe.element(static_cast<std::uint64_t>(2 * n - 1)) == static_cast<double>(n - 1) + 0.5);
    }
}
