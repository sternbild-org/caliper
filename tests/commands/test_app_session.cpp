// Tests of program dispatch, blueprint keyboard policy and the attached run adapter.
// The separate POSIX process case drives the hidden app through its command script.
// It reads the final launch state through Caliper API, stops the app with SIGTERM,
// and checks the files that the app left in the workspace.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include <caliper/live_net.h>
#include "compute/live/live_source.h"
#include "core/blueprint/blueprint.h"
#include "core/blueprint/format.h"
#include "core/error.h"
#include "core/events_gen.h"
#include "core/operators/operators.h"
#include "core/session/event.h"
#include "core/session/program_host.h"
#include "core/session/run_control.h"
#include "protocol/net/json.h"
#include "runtime/live/live_programs.h"
#include "support/app_session_run_link.h"
#include "support/program_link.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
using nlohmann::json;
using caliper_test::FakeLink;

// ---- the program host: the programs of operators and params (live/live_programs.h)

namespace {

const char* kProgramBlueprint = R"(caliper_blueprint = 4
[[source]]
id = "w"
catalog = "live:blocks.0.attn.proj.weight"
transform = [{ op = "surface", max_cells = 64 }]
[[program]]
id = "rows"
wgsl = """
struct Params { level: f32, count: u32 }
@group(0) @binding(0) var<storage, read> w: array<f32>;
@group(0) @binding(1) var<storage, read_write> out: array<f32>;
@group(0) @binding(2) var<uniform> params: Params;
@compute @workgroup_size(16)
fn run(@builtin(global_invocation_id) id: vec3<u32>) {
  if (id.x < params.count) { out[id.x] = w[id.x] * params.level; }
}
"""
inputs = [{ var = "w", source = "live:layers.0.weight" }]
output = { kind = "tensor", shape = [16] }
params = { level = { control = "gain", default = 0.5 }, count = 16 }
)";

double number_of(const caliper_net::Json& o, const char* key) {
    const caliper_net::Json* j = o.is_object() ? o.find(key) : nullptr;
    return j && j->is_number() ? j->as_double() : -1.0;
}

}  // namespace

TEST_CASE("app session: the program host sends an operator's program once the catalog gives its shape, and params as op params") {
    const cb::blueprint::ParseResult parsed = cb::blueprint::parse_toml(kProgramBlueprint);
    REQUIRE(parsed.ok());
    caliper_live::AppProgramHost host;
    RecordingProgramLink link;
    show_instrument(host, parsed.blueprint);
    host.pump(link, static_cast<cb::EventSink*>(nullptr));

    // The program goes out with its params at their defaults; the operator waits for a shape.
    auto sets = link.of(CALIPER_NET_PROGRAM_SET, "rows");
    REQUIRE(sets.size() == 1);
    const caliper_net::Json* params = sets[0].declaration.find("params");
    REQUIRE(params);
    CHECK(number_of(*params, "level") == 0.5);
    CHECK(number_of(*params, "count") == 16);
    CHECK(link.of(CALIPER_NET_PROGRAM_SET, "operator.w.0").empty());
    std::vector<cb::ProgramStatus> st = host.status();
    REQUIRE(st.size() == 1);
    CHECK(st[0].kind == "tensor");

    // A control moves, and the catalog gives (12, 40): op params for the program, a set for the operator.
    const cb::blueprint::SourceResolver resolver = [](const std::string& id) -> std::optional<cb::blueprint::ResolvedSource> {
        if (id != "live:blocks.0.attn.proj.weight") return std::nullopt;
        cb::blueprint::ResolvedSource r;
        r.kind = "live";
        r.dtype = "f32";
        r.shape = std::vector<std::int64_t>{12, 40};
        return r;
    };
    double gain = 0.75;
    const caliper_live::AppProgramHost::Evaluate evaluate = [&](const cb::blueprint::Reference& r) {
        return r.target == "gain" ? nlohmann::json(gain) : r.fallback;
    };
    CHECK(host.refresh(evaluate, &resolver));
    host.pump(link, static_cast<cb::EventSink*>(nullptr));
    CHECK(link.of(CALIPER_NET_PROGRAM_SET, "rows").size() == 1);   // no new set, no new hash
    auto ops = link.of(CALIPER_NET_PROGRAM_PARAMS, "rows");
    REQUIRE(ops.size() == 1);
    CHECK(number_of(ops[0].params, "level") == 0.75);
    auto op_sets = link.of(CALIPER_NET_PROGRAM_SET, "operator.w.0");
    REQUIRE(op_sets.size() == 1);
    const caliper_net::Json& d = op_sets[0].declaration;
    REQUIRE(d.find("builtin"));
    CHECK(d.find("builtin")->as_string() == "surface@1");
    const caliper_net::Json* shape = d.find("output")->find("shape");
    REQUIRE(shape);
    REQUIRE(shape->size() == 2);
    CHECK(shape->at(0).as_double() == 4);   // 12 by 40 in at most 64 cells pools with f = 3
    CHECK(shape->at(1).as_double() == 14);
    CHECK(op_sets[0].sha256.value_or("") == cb::operators::builtin_sha256("surface"));
    CHECK(number_of(*d.find("params"), "factor") == 3);

    // The same value again sends nothing; the script reports the operator running.
    CHECK_FALSE(host.refresh(evaluate, &resolver));
    caliper_live::ProgramAnswer a;
    a.programs = caliper_net::Json::array();
    caliper_net::Json item = caliper_net::Json::object();
    item.set("id", "operator.w.0");
    item.set("kind", "operator");
    item.set("state", "running");
    item.set("sha256", cb::operators::builtin_sha256("surface"));
    a.programs.push(std::move(item));
    link.answers.push_back(std::move(a));
    host.pump(link, static_cast<cb::EventSink*>(nullptr));
    st = host.status();
    REQUIRE(st.size() == 2);
    CHECK(st[1].id == "operator.w.0");
    CHECK(st[1].kind == "operator");
    CHECK(st[1].host == "script");
    CHECK(st[1].state == "running");

    // A new shape sends the operator again.
    const cb::blueprint::SourceResolver wider = [](const std::string&) -> std::optional<cb::blueprint::ResolvedSource> {
        cb::blueprint::ResolvedSource r;
        r.shape = std::vector<std::int64_t>{12, 50};
        return r;
    };
    CHECK(host.refresh(evaluate, &wider));
    host.pump(link, static_cast<cb::EventSink*>(nullptr));
    CHECK(link.of(CALIPER_NET_PROGRAM_SET, "operator.w.0").size() == 2);
}

TEST_CASE("blueprint page: Command K and Escape have one meaning each, by whether a panel has the focus") {
    using caliper_host::blueprint_key_action;
    using A = caliper_host::BlueprintKeyAction;
    CHECK(blueprint_key_action(true, false, true) == A::panel_prompt);    // the inline prompt in the panel
    CHECK(blueprint_key_action(true, false, false) == A::page_command);   // the page's command input
    CHECK(blueprint_key_action(false, true, true) == A::unfocus);         // Escape gives the focus up first
    CHECK(blueprint_key_action(false, true, false) == A::none);            // no focused panel
    CHECK(blueprint_key_action(false, false, true) == A::none);
    CHECK(blueprint_key_action(true, true, true) == A::panel_prompt);     // both in one frame: the command key
}

// ---- the app's run control (design/instruments.md, Run Control in App) ----------------

namespace {

struct Recorder final : cb::EventSink {
    std::vector<cb::Event> events;
    std::uint64_t push(cb::Event e) override {
        e.seq = events.size() + 1;
        events.push_back(std::move(e));
        return events.back().seq;
    }
    std::vector<json> fields() const {
        std::vector<json> out;
        for (const auto& e : events) out.push_back(e.fields);
        return out;
    }
};

}  // namespace

TEST_CASE("app session: the run control reads the attached script's CONTROLS as run.state") {
    caliper_host::AppRunControl rc;
    CHECK_FALSE(rc.state().attached);
    FakeLink link;
    rc.set_link(&link);
    cb::RunState st = rc.state();
    CHECK(st.attached);
    CHECK(st.script == "train.py");
    CHECK(st.control);
    CHECK(st.why_not.empty());
    CHECK(st.state == "running");
    CHECK(st.step == std::optional<std::int64_t>(12));
    CHECK_FALSE(st.steps_left);
    REQUIRE(st.params.size() == 3);
    CHECK(st.params[0].value == 0.01);
    CHECK(st.params[0].pending.is_null());
    CHECK(st.params[0].min == std::optional<double>(1e-5));
    CHECK(st.params[0].log);
    CHECK(st.params[0].help == "learning rate");
    CHECK(st.params[1].value == 32);
    CHECK(st.params[1].value.is_number_integer());
    CHECK(st.params[1].pending == 64);
    CHECK_FALSE(st.params[1].min);
    CHECK(st.params[2].value == "adam");
    CHECK(st.params[2].choices == std::vector<std::string>{"adam", "sgd"});
    REQUIRE(st.actions.size() == 1);
    CHECK(st.actions[0].name == "save");
    CHECK(cb::run_state_json(st)["params"][0]["max"] == 0.1);

    link.ctl.run_state = "stepping";
    link.ctl.steps_left = 3;
    CHECK(rc.state().steps_left == std::optional<std::int64_t>(3));
    // A connection that takes no control says why, as a sentence.
    link.acc = {false, "the server did not grant control"};
    st = rc.state();
    CHECK_FALSE(st.control);
    CHECK(st.why_not == "The server did not grant control.");
    link.acc = {true, ""};
    link.have = false;
    st = rc.state();
    CHECK_FALSE(st.control);
    CHECK(st.why_not == "The script has sent no controls yet.");
    CHECK(st.params.empty());
    link.is_attached = false;
    CHECK_FALSE(rc.state().attached);
}

TEST_CASE("app session: the run control sends CONTROL requests and maps the refusals to run errors") {
    caliper_host::AppRunControl rc;
    CHECK(rc.set_param("lr", 0.02).code == cb::kRunNotAttached);
    FakeLink link;
    rc.set_link(&link);
    CHECK(rc.set_param("lr", 0.02).ok());
    CHECK(rc.set_param("batch", 128).ok());
    CHECK(rc.set_param("optimizer", "sgd").ok());
    CHECK(rc.run_action("save").ok());
    CHECK(rc.pause(cb::RunPauseOp::pause, 0).ok());
    CHECK(rc.pause(cb::RunPauseOp::resume, 0).ok());
    CHECK(rc.pause(cb::RunPauseOp::step, 5).ok());
    REQUIRE(link.sent.size() == 7);
    CHECK(link.sent[0].op == "set");
    CHECK(link.sent[0].name == "lr");
    CHECK(link.sent[0].value == "0.02");
    CHECK(link.sent[1].value == "128");
    CHECK(link.sent[2].value == "\"sgd\"");
    CHECK(link.sent[3].op == "run");
    CHECK(link.sent[3].name == "save");
    CHECK(link.sent[4].op == "pause");
    CHECK(link.sent[5].op == "resume");
    CHECK(link.sent[6].op == "step");
    CHECK(link.sent[6].count == 5);

    link.refuse = "set lr: the hub refused it";
    cb::Error e = rc.set_param("lr", 0.03);
    CHECK(e.code == cb::kRunRefused);
    CHECK(e.message == "Set lr: the hub refused it.");
    // Before the first step, RunControls takes no pause, step or action.
    link.ctl.run_state = "none";
    link.refuse = "pause: the script has called no checkpoint yet";
    CHECK(rc.pause(cb::RunPauseOp::pause, 0).code == cb::kRunNoStep);
    CHECK(rc.run_action("save").code == cb::kRunNoStep);
    link.acc = {false, "the stream takes no control"};
    e = rc.pause(cb::RunPauseOp::resume, 0);
    CHECK(e.code == cb::kRunControlNotAllowed);
    CHECK(e.message == "The stream takes no control.");
}

TEST_CASE("app session: the run control exposes parameter refusals and session changes") {
    caliper_host::AppRunControl rc;
    FakeLink link;
    CHECK(rc.param_error("prompt").empty());
    rc.set_link(&link);
    CHECK(rc.set_param("prompt", "draft").ok());
    link.param_errors["prompt"] = "bad_value: refused";
    CHECK(rc.param_error("prompt") == "bad_value: refused");
    CHECK(rc.param_error("other").empty());
    const auto session = rc.control_session();
    link.session = "second";
    link.param_errors.clear();
    CHECK(rc.control_session() != session);
    CHECK(rc.param_error("prompt").empty());
    CHECK(link.sent.size() == 1);
    rc.set_link(nullptr);
    CHECK(rc.control_session().empty());
}

TEST_CASE("app session: the run control turns CONTROLS and action results into run events") {
    caliper_host::AppRunControl rc;
    FakeLink link;
    Recorder rec;
    rc.feed(rec);
    CHECK(rec.events.empty());   // no link: nothing attached, nothing changed

    // The attach, then the first CONTROLS as the baseline: the run state is
    // news, the registered values are not.
    rc.set_link(&link);
    rc.feed(rec);
    REQUIRE(rec.events.size() == 2);
    CHECK(rec.events[0].kind == cb::EventKind::run);
    CHECK(rec.events[0].origin == "script");
    CHECK(rec.events[0].panel.empty());
    CHECK(rec.fields()[0] == json{{"change", "attach"}, {"attached", true}, {"script", "train.py"}});
    CHECK(rec.fields()[1] == json{{"change", "state"}, {"state", "running"}, {"step", 12}});
    rc.feed(rec);
    CHECK(rec.events.size() == 2);   // nothing new

    // The script applies a pending value and a new one, and pauses.
    link.ctl.version = 2;
    link.ctl.step = 13;
    link.ctl.params[0].value = caliper_net::Json(0.05);   // lr, clamped by the script
    link.ctl.params[1].value = caliper_net::Json(int64_t(64));
    link.ctl.params[1].pending = caliper_net::Json();
    link.ctl.run_state = "paused";
    rc.feed(rec);
    REQUIRE(rec.events.size() == 5);
    CHECK(rec.fields()[2] == json{{"change", "state"}, {"state", "paused"}, {"step", 13}});
    CHECK(rec.fields()[3] == json{{"change", "param"}, {"name", "lr"}, {"value", 0.05}, {"step", 13}});
    CHECK(rec.fields()[4] == json{{"change", "param"}, {"name", "batch"}, {"value", 64}, {"step", 13}});

    // A value the script holds as pending is not applied yet.
    link.ctl.version = 3;
    link.ctl.params[0].pending = caliper_net::Json(0.001);
    rc.feed(rec);
    CHECK(rec.events.size() == 5);
    link.ctl.version = 4;
    link.ctl.params[0].pending = caliper_net::Json();
    link.ctl.params[0].value = caliper_net::Json(0.001);
    rc.feed(rec);
    REQUIRE(rec.events.size() == 6);
    CHECK(rec.fields()[5]["value"] == 0.001);

    // An action's end, once.
    link.results["save"] = {"saved at step 13", false, 100};
    rc.feed(rec);
    rc.feed(rec);
    REQUIRE(rec.events.size() == 7);
    CHECK(rec.fields()[6] == json{{"change", "action"}, {"name", "save"}, {"status", "ok"}, {"text", "saved at step 13"}});
    link.results["save"] = {"disk full", true, 200};
    rc.feed(rec);
    REQUIRE(rec.events.size() == 8);
    CHECK(rec.fields()[7]["status"] == "error");

    // The detach names the script that went.
    link.is_attached = false;
    rc.feed(rec);
    REQUIRE(rec.events.size() == 9);
    CHECK(rec.fields()[8] == json{{"change", "attach"}, {"attached", false}, {"script", "train.py"}});
}

TEST_CASE("app session: the run control reads the CONTROLS key interventions in the run control's form") {
    // The key as the script sends it (tests/support/fixtures/wire_v3/v3_2/controls_interventions.json).
    const json iv = json::parse(R"({"points": [
        {"point": "blocks.0.attn", "kind": "module", "module": "blocks.0.attn", "head": null, "type": "Attention",
         "shape": [8, 64, 128]},
        {"point": "blocks.0.attn#3", "kind": "head", "module": "blocks.0.attn", "head": 3, "type": "Attention",
         "shape": null}],
      "active": [
        {"point": "blocks.0.attn", "op": "ablate", "from_step": null, "until_step": null, "since_step": 1190,
         "state": "active"},
        {"point": "blocks.0.attn#3", "op": "ablate", "from_step": 1201, "until_step": 1300, "since_step": null,
         "state": "pending"}]})");
    const std::vector<cb::InterventionPoint> pts = caliper_host::intervention_points_of(iv);
    REQUIRE(pts.size() == 2);
    CHECK(pts[0].point == "blocks.0.attn");
    CHECK(pts[0].kind == "module");
    CHECK_FALSE(pts[0].head);
    CHECK(pts[0].shape == std::optional<std::vector<std::int64_t>>(std::vector<std::int64_t>{8, 64, 128}));
    CHECK(pts[1].kind == "head");
    CHECK(pts[1].head == std::optional<std::int64_t>(3));
    CHECK(pts[1].module == "blocks.0.attn");
    CHECK(pts[1].type == "Attention");
    CHECK_FALSE(pts[1].shape);
    const std::vector<cb::Intervention> ivs = caliper_host::interventions_of(iv);
    REQUIRE(ivs.size() == 2);
    CHECK(ivs[0].point == "blocks.0.attn#3");   // the pending one first
    CHECK(ivs[0].from_step == std::optional<std::int64_t>(1201));
    CHECK(ivs[0].until_step == std::optional<std::int64_t>(1300));
    CHECK_FALSE(ivs[0].since_step);
    CHECK(ivs[1].state == "active");
    CHECK(ivs[1].since_step == std::optional<std::int64_t>(1190));
    CHECK(caliper_host::intervention_points_of(json()).empty());
    CHECK(caliper_host::interventions_of(json::array()).empty());
}

TEST_CASE("app session: the run control reports each applied and each stopped intervention as a run event") {
    caliper_host::AppRunControl rc;
    Recorder rec;
    const auto key = [](const std::string& active) {
        return json::parse(R"({"points": [], "active": )" + active + "}");
    };
    // The first key is the baseline: what was applied before is no event.
    rc.feed_interventions(key(R"([{"point": "head", "op": "ablate", "from_step": null, "until_step": null,
                                   "since_step": 4, "state": "active"}])"),
                          12, true, rec);
    CHECK(rec.events.empty());
    rc.feed_interventions(key(R"([{"point": "head", "op": "ablate", "from_step": null, "until_step": null,
                                   "since_step": 4, "state": "active"},
                                  {"point": "blocks.0.attn#1", "op": "ablate", "from_step": null, "until_step": null,
                                   "since_step": null, "state": "pending"}])"),
                          13, false, rec);
    CHECK(rec.events.empty());   // pending is no change yet
    rc.feed_interventions(key(R"([{"point": "head", "op": "ablate", "from_step": null, "until_step": null,
                                   "since_step": 4, "state": "active"},
                                  {"point": "blocks.0.attn#1", "op": "ablate", "from_step": null, "until_step": null,
                                   "since_step": 15, "state": "active"}])"),
                          14, false, rec);
    REQUIRE(rec.events.size() == 1);
    CHECK(rec.events[0].kind == cb::EventKind::run);
    CHECK(rec.events[0].origin == "script");
    CHECK(rec.fields()[0] ==
          json{{"change", "intervene"}, {"point", "blocks.0.attn#1"}, {"op", "ablate"}, {"step", 15}});
    // A cleared point and an ended one stop: op null at the script's step.
    rc.feed_interventions(key(R"([{"point": "blocks.0.attn#1", "op": "ablate", "from_step": null,
                                   "until_step": 20, "since_step": 15, "state": "ended"}])"),
                          20, false, rec);
    REQUIRE(rec.events.size() == 3);
    CHECK(rec.fields()[1] == json{{"change", "intervene"}, {"point", "blocks.0.attn#1"}, {"op", nullptr}, {"step", 20}});
    CHECK(rec.fields()[2] == json{{"change", "intervene"}, {"point", "head"}, {"op", nullptr}, {"step", 20}});
}

TEST_CASE("app session: positioned feature events preserve the published group identity") {
    caliper_host::AppRunControl rc;
    Recorder rec;
    const auto member = [](const char* point, int feature, json positions) {
        return json{{"point", point}, {"kind", "clamp"}, {"feature", feature}, {"positions", positions},
                    {"value", 0.0}, {"state", "active"}, {"since_step", 1}};
    };
    json active = json::array({
        member("layers.4.mlp_out", 4257, {9}), member("layers.4.mlp_out", 11570, {9}),
        member("layers.4.mlp_out", 13154, {9}), member("layers.19.mlp_out", 12274, {9}),
        member("layers.19.mlp_out", 12274, {10})});
    rc.feed_interventions({{"active", active}}, 1, false, rec);
    REQUIRE(rec.events.size() == 5);
    rc.feed_interventions({{"active", active}}, 2, false, rec);
    CHECK(rec.events.size() == 5);
    active.erase(active.begin() + 3);
    rc.feed_interventions({{"active", active}}, 3, false, rec);
    REQUIRE(rec.events.size() == 6);
    CHECK(rec.fields().back() == json{{"change", "intervene"}, {"point", "layers.19.mlp_out"}, {"op", nullptr}, {"step", 3}});
    active.back()["since_step"] = 4;
    rc.feed_interventions({{"active", active}}, 4, false, rec);
    REQUIRE(rec.events.size() == 7);
    rc.feed_interventions({{"active", json::array()}}, 5, true, rec);
    CHECK(rec.events.size() == 11);
}

TEST_CASE("app session: position order and specification values do not change event identity") {
    caliper_host::AppRunControl rc;
    Recorder rec;
    json positioned{{"point", "layer|\"name"}, {"op", "scale"}, {"feature", 7}, {"positions", {10, 9}},
                    {"multiplier", 2.0}, {"state", "active"}, {"since_step", 1}};
    auto legacy = positioned;
    legacy.erase("positions");
    auto empty = positioned;
    empty["positions"] = json::array();
    json active = json::array({positioned, legacy, empty});
    rc.feed_interventions({{"active", active}}, 1, true, rec);
    active[0]["positions"] = {9, 10};
    active[0]["multiplier"] = 3.0;
    active[1]["feature"] = 8;
    rc.feed_interventions({{"active", active}}, 2, false, rec);
    CHECK(rec.events.empty());
    active.erase(active.begin());
    rc.feed_interventions({{"active", active}}, 3, false, rec);
    CHECK(rec.events.size() == 1);
    rc.feed_interventions({{"active", json::array()}}, 4, false, rec);
    CHECK(rec.events.size() == 3);
}

TEST_CASE("app session: an intervention that the script ended while the link was down is a run event at its return") {
    caliper_host::AppRunControl rc;
    FakeLink link;
    Recorder rec;
    const auto set = [&](const char* state) {
        const std::string text = std::string(R"({"points": [], "active": [{"point": "head", "op": "ablate",
            "from_step": null, "until_step": null, "since_step": 4, "state": ")") + state + R"("}]})";
        std::string err;
        REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &link.ctl.interventions, &err));
        ++link.ctl.version;
    };
    set("active");
    rc.set_link(&link);
    rc.feed(rec);   // the attach and the baseline: no intervene event
    const auto intervene = [&]() {
        std::vector<json> out;
        for (const json& f : rec.fields())
            if (f.value("change", "") == "intervene") out.push_back(f);
        return out;
    };
    CHECK(intervene().empty());
    link.is_attached = false;   // the viewer's link drops; the script ends it after the linger time
    rc.feed(rec);
    set("ended");
    link.ctl.step = 30;
    link.is_attached = true;
    rc.feed(rec);
    REQUIRE(intervene().size() == 1);
    CHECK(intervene()[0] == json{{"change", "intervene"}, {"point", "head"}, {"op", nullptr}, {"step", 30}});

    // Another script after a drop reports nothing of the first one's.
    set("active");
    rc.feed(rec);
    REQUIRE(intervene().size() == 2);   // applied again, at its step 4
    CHECK(intervene()[1]["op"] == "ablate");
    link.is_attached = false;
    rc.feed(rec);
    link.name = "other.py";
    set("ended");
    link.is_attached = true;
    rc.feed(rec);
    CHECK(intervene().size() == 2);
}

TEST_CASE("app session: the run control refuses interventions from a script that did not announce them") {
    caliper_host::AppRunControl rc;
    cb::Intervention i;
    i.point = "head";
    CHECK_FALSE(rc.interventions_supported());
    CHECK(rc.intervene_set(i).code == cb::kRunNotAttached);
    FakeLink link;   // its CONTROLS carry no key interventions
    rc.set_link(&link);
    CHECK_FALSE(rc.interventions_supported());
    CHECK(rc.intervention_points().empty());
    CHECK(rc.interventions().empty());
    CHECK(rc.intervene_set(i).code == cb::kInterveneNotSupported);
    CHECK(rc.intervene_clear("").code == cb::kInterveneNotSupported);
    CHECK(link.sent.empty());
}

TEST_CASE("app session: the run control reads the link's key interventions and sends intervene through the link") {
    caliper_host::AppRunControl rc;
    FakeLink link;
    const std::string text = R"({"points": [{"point": "blocks.0.attn", "kind": "module", "module": "blocks.0.attn",
        "head": null, "type": "Attention", "shape": null}], "active": []})";
    std::string err;
    REQUIRE(caliper_net::Json::parse(text.data(), text.size(), &link.ctl.interventions, &err));
    rc.set_link(&link);
    CHECK(rc.interventions_supported());
    const std::vector<cb::InterventionPoint> pts = rc.intervention_points();
    REQUIRE(pts.size() == 1);
    CHECK(pts[0].point == "blocks.0.attn");
    CHECK(rc.interventions().empty());
    cb::Intervention i;
    i.point = "blocks.0.attn";
    CHECK(rc.intervene_set(i).ok());
    CHECK(rc.intervene_clear("blocks.0.attn").ok());
    CHECK(rc.intervene_clear("").ok());
    REQUIRE(link.sent.size() == 3);
    CHECK(link.sent[0].op == "intervene");
    CHECK(json::parse(link.sent[0].value) == json{{"set", {{"point", "blocks.0.attn"}, {"op", "ablate"},
                                                           {"from_step", nullptr}, {"until_step", nullptr}}}});
    CHECK(json::parse(link.sent[1].value) == json{{"clear", "blocks.0.attn"}});
    CHECK(json::parse(link.sent[2].value) == json{{"clear_all", true}});
}

TEST_CASE("app session: structured intervention fields survive both adapters") {
    caliper_host::AppRunControl control;
    FakeLink link;
    control.set_link(&link);
    const json specification{{"point","layers.0.mlp_out"},{"kind","clamp"},{"feature",3},{"value",-.5},
                             {"positions",{1}},{"dictionary","fixture"}};
    json entry = specification;
    entry.update(json{{"op","clamp"},{"from_step",nullptr},{"until_step",nullptr},
                      {"since_step",12},{"state","active"}});
    const auto metadata = json{{"points",json::array()},{"active",json::array({entry})}}.dump();
    std::string error;
    REQUIRE(caliper_net::Json::parse(metadata.data(),metadata.size(),&link.ctl.interventions,&error));
    const auto list = control.interventions();
    REQUIRE(list.size() == 1);
    CHECK(list[0].specification == entry);
    CHECK_FALSE(control.intervene_set(list[0]));
    REQUIRE(link.sent.size() == 1);
    const auto sent = json::parse(link.sent[0].value).at("set");
    for (auto it = specification.begin(); it != specification.end(); ++it) CHECK(sent[it.key()] == it.value());
    CHECK_FALSE(sent.contains("state"));
    CHECK_FALSE(sent.contains("since_step"));
}
