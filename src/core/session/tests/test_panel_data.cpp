// Tests of panel.data, one panel's data for the browser's blueprint page
// (panel_data.h): the dashboard's three panels from a saved instrument and from
// the open blueprint, the version and `known`, the native runtime's bounds on each
// primitive, the states and errors, blueprint.get of a saved instrument, and the viewer
// origin, which runs reads only.
#include <core/blueprint/format.h>
#include <core/session/frame_snapshot.h>
#include <core/session/page_snapshot.h>
#include <core/session/panel_data.h>
#include <core/session/run_control.h>
#include <core/session/session.h>

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <thread>
#include <utility>

#include "core/session/tests/helpers.h"
#include "core/session/tests/parquet_writer.h"
#include "protocol/caliper_codes.gen.h"

using namespace caliper_builder;
using namespace session_test;
using nlohmann::json;

namespace {

std::vector<unsigned char> unbase64(const std::string& s) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<unsigned char> out;
    unsigned int acc = 0;
    int bits = 0;
    for (char c : s) {
        const int v = val(c);
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

// An array of the result as doubles, checking its dtype and shape.
std::vector<double> numbers(const json& a, const std::string& dtype, const std::vector<std::int64_t>& shape) {
    REQUIRE(a.is_object());
    CHECK(a["dtype"] == dtype);
    CHECK(a["shape"].get<std::vector<std::int64_t>>() == shape);
    const auto bytes = unbase64(a["base64"].get<std::string>());
    std::vector<double> out;
    if (dtype == "f32") {
        REQUIRE(bytes.size() % 4 == 0);
        for (std::size_t i = 0; i < bytes.size(); i += 4) {
            float f;
            std::memcpy(&f, bytes.data() + i, 4);
            out.push_back(f);
        }
    } else {
        REQUIRE(bytes.size() % 8 == 0);
        for (std::size_t i = 0; i < bytes.size(); i += 8) {
            double d;
            std::memcpy(&d, bytes.data() + i, 8);
            out.push_back(d);
        }
    }
    return out;
}

const char* const kDashboard = R"toml(caliper_blueprint = 4
[instrument]
title = "Run 42"
[[source]]
id = "metrics"
catalog = "table:run42_metrics"
[[source]]
id = "attn"
catalog = "tensor:attn_weights"
  [[source.transform]]
  op = "slice"
  axis = 0
  index = 0
  [[source.transform]]
  op = "reduce"
  axis = 0
  fn = "mean"
  [[source.transform]]
  op = "normalise"
  mode = "minmax"
[[panel]]
id = "curves"
primitive = "series"
title = "Loss and accuracy"
bind = { x = "metrics.step", y = ["metrics.loss", "metrics.accuracy"] }
options = { y_log = true }
[[panel]]
id = "attention"
primitive = "heatmap"
bind = { values = "attn" }
options = { colormap = "magma", range = [0.0, 1.0] }
[[panel]]
id = "rows"
primitive = "table"
bind = { rows = "metrics" }
options = { columns = ["step", "loss"] }
[layout]
split = "vertical"
ratio = 0.65
children = [{ split = "horizontal", children = ["curves", "attention"] }, "rows"]
)toml";

struct Fixture {
    std::string ws;
    std::unique_ptr<Session> s;
    explicit Fixture(const std::string& name) {
        ws = fresh_dir(name) + "/workspace";
        // step 0..9, loss 1 / (step + 1), accuracy step / 10 (0 at step 0,
        // which a log axis cannot show).
        write_parquet(ws + "/data/run42_metrics.parquet",
                      "SELECT range AS step, 1.0 / CAST(range + 1 AS DOUBLE) AS loss, "
                      "CAST(range AS DOUBLE) / 10 AS accuracy FROM range(10)");
        std::vector<float> w(96);
        for (int i = 0; i < 96; ++i) w[i] = static_cast<float>(i);
        write_safetensors_f32(ws + "/data/attn.safetensors", "weights", {2, 3, 4, 4}, w);
        s = open_session(ws);
        ok(*s, "data.import", {{"paths", {"data/run42_metrics.parquet", "data/attn.safetensors"}}});
        ok(*s, "blueprint.new");
    }
};

json panel_data(Session& s, json args, CommandOrigin origin = CommandOrigin::ui) {
    return ok(s, "panel.data", std::move(args), origin);
}

}  // namespace

TEST_CASE("panel.data gives the dashboard's three panels from the saved instrument, bounded and versioned") {
    Fixture f("dashboard");
    ok(*f.s, "blueprint.set_text", {{"text", kDashboard}});
    ok(*f.s, "instrument.save", {{"id", "dash"}});
    // Another blueprint is open now; the saved instrument is still what instrument reads.
    ok(*f.s, "blueprint.new", {{"title", "Other"}});

    const json got = ok(*f.s, "blueprint.get", {{"instrument", "dash"}});
    CHECK(got["id"] == "dash");
    CHECK(got["path"] == "instruments/dash/dash.blueprint.toml");
    CHECK(got["dirty"] == false);
    CHECK(got["json"]["panel"].size() == 3);
    CHECK(ok(*f.s, "blueprint.get")["id"].is_null());
    CHECK(ok(*f.s, "blueprint.get")["json"]["instrument"]["title"] == "Other");

    // The series: x from the step column, the accuracy of step 0 left out by
    // the log axis but counted, and its last value.
    const json curves = panel_data(*f.s, {{"instrument", "dash"}, {"panel", "curves"}});
    CHECK(curves["primitive"] == "series");
    CHECK(curves["unchanged"] == false);
    CHECK(curves["error"].is_null());
    CHECK(curves["state"].is_null());
    CHECK(curves["version"].get<std::string>().size() == 16);
    const json& d = curves["data"];
    CHECK(d["x_index"] == false);
    CHECK(d["steps"] == 10);
    REQUIRE(d["lines"].size() == 2);
    CHECK(d["lines"][0]["binding"] == "metrics.loss");
    // The names the app draws the lines under: a column by its column, and the x by its column.
    CHECK(d["lines"][0]["name"] == "loss");
    CHECK(d["lines"][1]["name"] == "accuracy");
    CHECK(d["x_name"] == "step");
    CHECK(d["lines"][0]["row"].is_null());
    CHECK(d["lines"][0]["count"] == 10);
    CHECK(numbers(d["lines"][0]["x"], "f64", {10}) == std::vector<double>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    const auto loss = numbers(d["lines"][0]["y"], "f64", {10});
    for (int i = 0; i < 10; ++i) CHECK(loss[i] == doctest::Approx(1.0 / (i + 1)));
    CHECK(d["lines"][1]["binding"] == "metrics.accuracy");
    CHECK(numbers(d["lines"][1]["x"], "f64", {9}).front() == 1.0);
    CHECK(d["lines"][1]["last"].get<double>() == doctest::Approx(0.9));

    // The heatmap: layer 0, the mean over heads, minmax: (4r + c) / 15.
    const json heat = panel_data(*f.s, {{"instrument", "dash"}, {"panel", "attention"}});
    CHECK(heat["data"]["source_rows"] == 4);
    CHECK(heat["data"]["stride_rows"] == 1);
    const auto v = numbers(heat["data"]["values"], "f32", {4, 4});
    for (int i = 0; i < 16; ++i) CHECK(v[i] == doctest::Approx(i / 15.0));

    // The table: the chosen columns, with their types, and every row.
    const json rows = panel_data(*f.s, {{"instrument", "dash"}, {"panel", "rows"}});
    CHECK(rows["data"]["columns"] == json::parse(R"([{"name":"step","type":"BIGINT"},{"name":"loss","type":"DOUBLE"}])"));
    CHECK(rows["data"]["rows"].size() == 10);
    CHECK(rows["data"]["rows"][3][0] == 3);
    CHECK(rows["data"]["total_rows"] == 10);
    CHECK(rows["data"]["truncated"] == false);

    // known: unchanged without data until the blueprint or the catalog changes.
    const std::string version = rows["version"];
    const json same = panel_data(*f.s, {{"instrument", "dash"}, {"panel", "rows"}, {"known", version}});
    CHECK(same["unchanged"] == true);
    CHECK(same["data"].is_null());
    CHECK(same["version"] == version);
    CHECK(panel_data(*f.s, {{"instrument", "dash"}, {"panel", "curves"}, {"known", version}})["unchanged"] == false);
    // A loader run moves the catalog's revision.
    const json loaders = ok(*f.s, "loader.list");
    ok(*f.s, "loader.run", {{"id", loaders["loaders"][0]["id"]}});
    const json after = panel_data(*f.s, {{"instrument", "dash"}, {"panel", "rows"}, {"known", version}});
    CHECK(after["unchanged"] == false);
    CHECK(after["version"] != version);

    // Errors of the arguments.
    CHECK(err(*f.s, "panel.data", {{"instrument", "dash"}, {"panel", "nope"}}) == "panel.not_found");
    CHECK(err(*f.s, "panel.data", {{"instrument", "gone"}, {"panel", "rows"}}) == "instrument.not_found");
    CHECK(err(*f.s, "blueprint.get", {{"instrument", "gone"}}) == "instrument.not_found");
    // Without instrument, the open blueprint, which has no such panel.
    CHECK(err(*f.s, "panel.data", {{"panel", "rows"}}) == "panel.not_found");
}

TEST_CASE("panel.data keeps the native runtime's bounds on every primitive") {
    Fixture f("bounds");
    // 10,000 steps, 1,500 rows, a 3,000 x 10 grid, 150,000 points with class
    // labels, a long text cell.
    write_parquet(f.ws + "/data/long.parquet",
                  "SELECT range AS step, sin(range / 100.0) AS v, CAST(range % 5 AS INTEGER) AS label, "
                  "repeat('x', 300) AS note FROM range(10000)");
    std::vector<float> big(30000);
    for (int i = 0; i < 30000; ++i) big[i] = static_cast<float>(i);
    write_safetensors_f32(f.ws + "/data/grid.safetensors", "g", {3000, 10}, big);
    std::vector<float> cloud(300000);
    for (int i = 0; i < 300000; ++i) cloud[i] = static_cast<float>(i % 1000);
    write_safetensors_f32(f.ws + "/data/cloud.safetensors", "p", {150000, 2}, cloud);
    ok(*f.s, "data.import", {{"paths", {"data/long.parquet", "data/grid.safetensors", "data/cloud.safetensors"}}});
    ok(*f.s, "blueprint.set_text", {{"text", R"toml(caliper_blueprint = 4
[[source]]
id = "long"
catalog = "table:long"
[[source]]
id = "grid"
catalog = "tensor:grid_g"
[[source]]
id = "cloud"
catalog = "tensor:cloud_p"
[[panel]]
id = "line"
primitive = "series"
bind = { y = "long.v" }
[[panel]]
id = "rowlines"
primitive = "series"
bind = { y = "grid" }
[[panel]]
id = "heat"
primitive = "heatmap"
bind = { values = "grid" }
[[panel]]
id = "pts"
primitive = "points"
bind = { positions = "cloud" }
[[panel]]
id = "cls"
primitive = "points"
bind = { x = "long.step", y = "long.v", color = "long.label" }
[[panel]]
id = "hist"
primitive = "histogram"
bind = { values = "grid" }
options = { bins = 10 }
[[panel]]
id = "tab"
primitive = "table"
bind = { rows = "long" }
[[panel]]
id = "note"
primitive = "text"
bind = { value = "long.v" }
options = { text = "Last value" }
)toml"}});

    const json line = panel_data(*f.s, {{"panel", "line"}});
    CHECK(line["data"]["x_index"] == true);
    CHECK(line["data"]["x_name"] == "step");
    CHECK(line["data"]["lines"][0]["name"] == "v");
    // A tensor's rows go by the source's name (its catalog name after the colon) and the row, as in the app.
    const json rows2 = panel_data(*f.s, {{"panel", "rowlines"}});
    REQUIRE(rows2["data"]["lines"].size() == 64);
    CHECK(rows2["data"]["lines"][0]["name"] == "grid_g[0]");
    CHECK(rows2["data"]["lines"][63]["name"] == "grid_g[63]");
    CHECK(line["data"]["lines"][0]["count"] == 10000);
    const auto ys = numbers(line["data"]["lines"][0]["y"], "f64",
                            {line["data"]["lines"][0]["y"]["shape"][0].get<std::int64_t>()});
    CHECK(ys.size() <= 2 * 2048 + 2);
    CHECK(ys.size() > 2048);
    REQUIRE(line["bounds"].size() == 1);
    CHECK(line["bounds"][0].get<std::string>().rfind("series long.v decimated from 10000 to ", 0) == 0);

    const json heat = panel_data(*f.s, {{"panel", "heat"}});
    CHECK(heat["data"]["source_rows"] == 3000);
    CHECK(heat["data"]["stride_rows"] == 2);
    CHECK(heat["data"]["stride_cols"] == 1);
    const auto hv = numbers(heat["data"]["values"], "f32", {1500, 10});
    CHECK(hv[10] == 20.0);   // row 1 of the sample is row 2 of the grid
    CHECK(heat["bounds"][0] == "heatmap sampled from 3000x10 to 1500x10");

    const json pts = panel_data(*f.s, {{"panel", "pts"}});
    CHECK(pts["data"]["total"] == 150000);
    CHECK(pts["data"]["stride"] == 2);
    CHECK(pts["data"]["three_d"] == false);
    CHECK(numbers(pts["data"]["x"], "f32", {75000}).size() == 75000);
    CHECK(pts["data"]["color"].is_null());

    // A colour column of an integer type: the page applies the class-label rule.
    const json cls = panel_data(*f.s, {{"panel", "cls"}});
    CHECK(cls["data"]["color_integer"] == true);
    const auto labels = numbers(cls["data"]["color"], "f32", {10000});
    CHECK(labels[7] == 2.0);

    // A histogram sends its counts, never the values.
    const json hist = panel_data(*f.s, {{"panel", "hist"}});
    CHECK(hist["data"]["counts"].size() == 10);
    CHECK(hist["data"]["counts"][0] == 3000.0);
    CHECK(hist["data"]["lo"] == 0.0);
    CHECK(hist["data"]["hi"] == 29999.0);
    CHECK(hist["data"]["total"] == 30000.0);

    // A table: 1,000 rows, a text cell cut at 256 characters and an ellipsis.
    const json tab = panel_data(*f.s, {{"panel", "tab"}});
    CHECK(tab["data"]["rows"].size() == 1000);
    CHECK(tab["data"]["total_rows"] == 10000);
    const std::string note = tab["data"]["rows"][0][3];
    CHECK(note == std::string(256, 'x') + "\xE2\x80\xA6");
    CHECK(tab["bounds"][0] == "table cut from 10000 to 1000 rows");

    // A text panel: the last value only.
    const json text = panel_data(*f.s, {{"panel", "note"}});
    CHECK(text["data"]["value"].get<double>() == doctest::Approx(std::sin(9999 / 100.0)));
}

TEST_CASE("the help of panel.data names each field that it gives for a panel kind") {
    Fixture f("described-fields");
    std::string text = R"toml(caliper_blueprint = 4
[[source]]
id = "metrics"
catalog = "table:run42_metrics"
[[source]]
id = "attn"
catalog = "tensor:attn_weights"
[[source]]
id = "grid"
catalog = "tensor:attn_weights"
  [[source.transform]]
  op = "slice"
  axis = 0
  index = 0
  [[source.transform]]
  op = "reduce"
  axis = 0
  fn = "mean"
)toml";
    const std::pair<const char*, const char*> panels[] = {
        {"series", "x = \"metrics.step\", y = [\"metrics.loss\", \"metrics.accuracy\"]"},
        {"heatmap", "values = \"grid\""},
        {"image", "values = \"grid\""},
        {"points", "x = \"metrics.step\", y = \"metrics.loss\""},
        {"histogram", "values = \"grid\""},
        {"table", "rows = \"metrics\""},
        {"text", "value = \"metrics.loss\""},
        {"ui", "weights = \"attn\", rows = \"metrics\""},
    };
    for (const auto& [kind, bind] : panels) text += panel_text(kind, kind, bind);
    ok(*f.s, "blueprint.set_text", {{"text", text}});
    // The id of each panel is its kind.
    for (const char* kind : {"heatmap", "image", "points", "histogram", "table", "text"}) {
        const json r = panel_data(*f.s, {{"panel", kind}});
        REQUIRE_MESSAGE(r["data"].is_object(), r.dump());
        check_panel_fields(kind, keys_of(r["data"]));
    }
    // The help names the fields of a line beside the fields of the series.
    const json series = panel_data(*f.s, {{"panel", "series"}});
    REQUIRE(series["data"]["lines"].size() == 2);
    CHECK(series["data"]["x_name"] == "step");
    CHECK(series["data"]["lines"][0]["name"] == "loss");
    std::set<std::string> given = keys_of(series["data"]);
    given.merge(keys_of(series["data"]["lines"][0]));
    check_panel_fields("series", given);

    const json ui = panel_data(*f.s, {{"panel", "ui"}});
    REQUIRE(ui["data"].is_object());
    CHECK(ui["data"]["tensors"].contains("weights"));
    CHECK(ui["data"]["raw_sources"].contains("weights"));
    CHECK(ui["data"]["tables"].contains("rows"));
    check_panel_fields("ui", keys_of(ui["data"]));
}

TEST_CASE("panel.data reports a state or the resolver's error in place of data") {
    Fixture f("states");
    ok(*f.s, "blueprint.set_text", {{"text", R"toml(caliper_blueprint = 4
[[source]]
id = "m"
catalog = "table:run42_metrics"
[[source]]
id = "w"
catalog = "tensor:attn_weights"
[[source]]
id = "q"
sql = "SELECT step FROM run42_metrics WHERE step > 100"
[[source]]
id = "live"
catalog = "live:run/attn"
[[panel]]
id = "none"
primitive = "histogram"
bind = { values = "q.step" }
[[panel]]
id = "off"
primitive = "heatmap"
bind = { values = "live" }
)toml"}});
    // Data that does not fit its slot, which the validator lets through
    // when the shapes are not known: a heatmap of a rank-1 tensor.
    blueprint::Blueprint s = f.s->open_blueprint()->blueprint;
    blueprint::Panel heat;
    heat.id = "flat";
    heat.primitive = blueprint::Primitive::heatmap;
    s.panels.push_back(heat);
    PanelData d;
    d.panel = "flat";
    d.primitive = blueprint::Primitive::heatmap;
    SlotData slot;
    slot.slot = "values";
    slot.binding = slot.source = "w";
    std::vector<uint8_t> bytes(12, 0);
    auto made = TensorData::from_bytes(DType::f32, {3}, bytes);
    REQUIRE(made.error.ok());
    slot.tensor = made.tensor;
    d.slots.push_back(slot);
    const json flat = panel_data_result(s, d, 0);
    CHECK(flat["state"] == json{{"kind", "mismatch"}, {"detail", "w"}});
    CHECK(flat["data"].is_null());
    const json none = panel_data(*f.s, {{"panel", "none"}});
    CHECK(none["state"] == json{{"kind", "empty"}, {"detail", "q.step"}});
    const json off = panel_data(*f.s, {{"panel", "off"}});
    CHECK(off["error"]["code"] == "resolve.unavailable");
    CHECK(off["data"].is_null());
}

TEST_CASE("the viewer origin runs reads and is refused every command that changes the workspace") {
    Fixture f("viewer");
    ok(*f.s, "blueprint.set_text", {{"text", kDashboard}});
    ok(*f.s, "instrument.save", {{"id", "dash"}});
    const std::string journal = read_text(f.ws + "/journal/commands.jsonl");
    CHECK(panel_data(*f.s, {{"instrument", "dash"}, {"panel", "rows"}}, CommandOrigin::viewer)["data"]["rows"].size() == 10);
    CHECK(ok(*f.s, "blueprint.get", {{"instrument", "dash"}}, CommandOrigin::viewer)["id"] == "dash");
    CHECK(ok(*f.s, "instrument.list", json::object(), CommandOrigin::viewer)["instruments"].size() == 1);
    for (const auto& call : std::vector<std::pair<std::string, json>>{
             {"panel.remove", {{"id", "rows"}}},
             {"blueprint.set_text", {{"text", "caliper_blueprint = 4\n"}}},
             {"instrument.save", {{"overwrite", true}}},
             {"history.undo", json::object()},
             {"loader.delete", {{"id", "run42_metrics"}}}}) {
        const std::string& name = call.first;
        CAPTURE(name);
        const auto r = invoke(*f.s, name, call.second, CommandOrigin::viewer);
        CHECK_FALSE(r.ok);
        CHECK(r.error.code == "command.not_allowed");
        CHECK(r.error.where == "origin");
    }
    // Nothing changed and nothing was journaled.
    CHECK(f.s->open_blueprint()->blueprint.panels.size() == 3);
    CHECK(read_text(f.ws + "/journal/commands.jsonl") == journal);
    CHECK(command_origin_from_name("viewer") == CommandOrigin::viewer);
    CHECK(std::string(command_origin_name(CommandOrigin::viewer)) == "viewer");
}

TEST_CASE("the version of a panel's data follows the blueprint, the catalog's revision and the generation") {
    const blueprint::Blueprint a = parse_fixture("dashboard.blueprint.toml");
    blueprint::Blueprint b = a;
    b.instrument.title = "Run 43";
    const std::string v = panel_data_version(a, "rows", 1, 0);
    CHECK(v.size() == 16);
    CHECK(panel_data_version(a, "rows", 1, 0) == v);
    CHECK(panel_data_version(a, "curves", 1, 0) != v);
    CHECK(panel_data_version(b, "rows", 1, 0) != v);
    CHECK(panel_data_version(a, "rows", 2, 0) != v);
    CHECK(panel_data_version(a, "rows", 1, 7) != v);
    const json u = panel_data_unchanged(a, "rows", v);
    CHECK(u["unchanged"] == true);
    CHECK(u["primitive"] == "table");
}

TEST_CASE("panel.data exposes scalar history snapshots as one-sample UI series") {
    blueprint::Blueprint bp;
    blueprint::Panel panel;
    panel.id = "control";
    panel.primitive = blueprint::Primitive::ui;
    bp.panels.push_back(panel);
    PanelData data;
    data.panel = panel.id;
    data.primitive = panel.primitive;
    SlotData slot;
    slot.slot = "lr";
    slot.kind = SlotData::Kind::tensor;
    auto scalar = TensorData::allocate(DType::f32, {});
    REQUIRE(scalar.error.ok());
    const float value = 0.25f;
    std::memcpy(scalar.tensor.mutable_data(), &value, sizeof(value));
    slot.tensor = std::move(scalar.tensor);
    slot.snapshot_step = 88;
    data.slots.push_back(std::move(slot));
    const auto encoded = panel_data_result(bp, data, 1);
    REQUIRE(encoded["error"].is_null());
    const auto& series = encoded["data"]["series"]["lr"];
    CHECK(numbers(series["x"], "f64", {1}) == std::vector<double>{88});
    CHECK(numbers(series["y"], "f64", {1}) == std::vector<double>{0.25});
    CHECK(encoded["data"]["tensors"]["lr"]["shape"].empty());
}

TEST_CASE("Replies keep the cursor, steps and values when the receiver replaces a sample") {
    struct Live final : CatalogDataSource {
        ServedData sample;
        std::uint64_t generation(const std::string&) override { return sample.generation; }
        ServedData read(const std::string&, const ServedRequest&) override { return sample; }
    };
    struct Run final : RunControl {
        std::function<void()> after_cursor;
        bool attached = true;
        RunState state() override {
            if (auto action = std::exchange(after_cursor, {})) action();
            RunState result;
            result.attached = attached;
            result.state = attached ? "running" : "exited";
            return result;
        }
        Error set_param(const std::string&, const json&) override { return {}; }
        Error run_action(const std::string&) override { return {}; }
        Error pause(RunPauseOp, std::int64_t) override { return {}; }
    } run;
    auto s = open_session(fresh_dir("one-history-view") + "/workspace");
    auto live = std::make_shared<Live>();
    REQUIRE(s->data_sources().set(CatalogKind::live, live));
    ok(*s, "blueprint.new");
    blueprint::Blueprint page;
    blueprint::Source input;
    input.id = "act";
    input.catalog = "live:act";
    input.history = 1;
    page.sources.push_back(input);
    blueprint::Panel panel{"view", blueprint::Primitive::ui};
    panel.bind["values"].bindings = {"act"};
    page.panels.push_back(panel);
    ok(*s, "blueprint.set_text", {{"text", blueprint::to_toml(page)}});
    const auto sample = [](float value) {
        auto result = TensorData::allocate(DType::f32, {1});
        REQUIRE(result.error.ok());
        *reinterpret_cast<float*>(result.tensor.mutable_data()) = value;
        return result.tensor;
    };
    const auto publish = [&](std::int64_t step, const TensorData& value) {
        ++live->sample.generation;
        live->sample.step = step;
        live->sample.tensor = value;
        s->history().append_view("live:act", step, value);
    };
    const auto first = sample(10), next = sample(20);
    s->set_run_control(&run);
    SUBCASE("a named run keeps its steps after detach but has no live tensor") {
        s->history().select_run("training");
        publish(10, first);
        const auto attached = s->publish_frame()->page;
        REQUIRE(attached);
        REQUIRE(attached->panels.front()->slots.size() == 1);

        run.attached = false;
        live->sample = {};
        live->sample.error = Error(caliper_codes::kResolveUnavailable, "No live session is attached.");
        const auto detached = s->publish_frame()->page;
        REQUIRE(detached);
        CHECK(detached->cursor.live);
        CHECK(detached->kept_steps == std::vector<std::int64_t>{10});
        const auto& panel = *detached->panels.front();
        REQUIRE(panel.sources.size() == 1);
        CHECK(panel.sources.front().state == caliper::SourceState::unavailable);
        CHECK(panel.slots.empty());

        ok(*s, "cursor.set", {{"step", 10}});
        const auto held = s->publish_frame()->page;
        REQUIRE(held);
        REQUIRE(held->panels.front()->slots.size() == 1);
        CHECK(held->panels.front()->slots.front().tensor.element(0) == 10);
    }
    SUBCASE("the first publication after the cursor waits for the next page") {
        run.after_cursor = [&] { std::thread([&] { publish(20, next); }).join(); };
        const auto page = s->publish_frame()->page;
        REQUIRE(page);
        REQUIRE(page->shown.size() == 1);
        CHECK(page->shown.front()->phase() == ShownPanel::Phase::loading);
        CHECK(page->panels.front()->slots.empty());
        const auto later = s->publish_frame()->page;
        REQUIRE(later);
        REQUIRE(later->shown.size() == 1);
        CHECK(later->shown.front()->phase() == ShownPanel::Phase::settled);
    }
    const auto replace_during_read = [&] {
        publish(10, first);
        run.after_cursor = [&] {
            // The command waits until the receiver evicts 10 from the depth-one source.
            std::thread receiver([&] { publish(20, next); });
            receiver.join();
        };
    };

    SUBCASE("page.snapshot") {
        replace_during_read();
        const auto check = [&](std::int64_t step, double value) {
            const auto decoded = page_snapshot_from_json(ok(*s, "page.snapshot"));
            REQUIRE_MESSAGE(decoded.ok(), decoded.why);
            REQUIRE(decoded.snapshot.frame);
            const auto& page = *decoded.snapshot.frame;
            CHECK(page.cursor.latest == step);
            CHECK(page.kept_steps == std::vector<std::int64_t>{step});
            REQUIRE(page.panels.size() == 1);
            REQUIRE(page.panels.front()->slots.size() == 1);
            const auto& slot = page.panels.front()->slots.front();
            CHECK(slot.snapshot_step == step);
            CHECK(slot.tensor.element(0) == value);
        };
        check(10, 10);
        REQUIRE_FALSE(run.after_cursor);
        check(20, 20);
        const auto owner = next.storage_owner();
        const auto before = owner.use_count();
        // A copy of either the source ring or the raw ring adds an owner of this tensor.
        run.after_cursor = [&] { CHECK(owner.use_count() - before == 0); };
        check(20, 20);
        REQUIRE_FALSE(run.after_cursor);
        s->history().append_view("live:act", 20, sample(21));
        check(20, 21);
    }
    SUBCASE("panel.data and known") {
        replace_during_read();
        const auto check = [&](std::int64_t step, double value, const std::string& known = "") {
            json args = {{"panel", "view"}};
            if (!known.empty()) args["known"] = known;
            const auto reply = panel_data(*s, args);
            REQUIRE(reply.at("unchanged") == false);
            const auto& data = reply.at("data");
            CHECK(data.at("cursor_info").at("latest") == step);
            CHECK(data.at("cursor_info").at("steps") == json::array({step}));
            REQUIRE(data.at("bound_sources").size() == 1);
            CHECK(data.at("bound_sources").at(0).at("step") == step);
            const auto& tensor = data.at("tensors").at("values").at("values");
            CHECK(numbers(tensor, "f64", {1}) == std::vector<double>{value});
            return reply.at("version").get<std::string>();
        };
        const auto at10 = check(10, 10);
        REQUIRE_FALSE(run.after_cursor);
        const auto at20 = check(20, 20, at10);
        CHECK(panel_data(*s, {{"panel", "view"}, {"known", at20}}).at("unchanged") == true);
        s->history().append_view("live:act", 20, sample(21));
        check(20, 21, at20);
    }
    SUBCASE("cursor.get keeps the ranges of the cursor through eviction") {
        publish(10, first);
        const auto reply = ok(*s, "cursor.get");
        auto view = s->history().read_view();
        const auto cursor = view->cursor();
        std::thread receiver([&] { publish(20, next); });
        receiver.join();
        const auto ranges = view->kept();
        REQUIRE(ranges.size() == 1);
        CHECK(cursor.latest == 10);
        CHECK(reply.at("cursor").at("latest") == cursor.latest);
        CHECK(ranges.front().first == cursor.latest);
        CHECK(ranges.front().last == cursor.latest);
        CHECK(reply.at("sources").at(0).at("first") == ranges.front().first);
        CHECK(reply.at("sources").at(0).at("last") == ranges.front().last);
        const auto later = ok(*s, "cursor.get");
        CHECK(later.at("cursor").at("latest") == 20);
        CHECK(later.at("sources").at(0).at("first") == 20);
        CHECK(later.at("sources").at(0).at("last") == 20);
    }
}
