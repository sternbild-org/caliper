// The host compares panel data with the run and its accepted evaluations.

#include "app/alive/alive_host.h"
#include "app/alive/freshness.h"
#include "compute/live/live_source.h"
#include "core/catalog/catalog_entry.h"
#include "core/commands/command.h"
#include "core/loaders/tensor.h"
#include "core/session/evaluation_scope.h"
#include "core/session/history.h"
#include "core/session/program_host.h"
#include "core/session/resolve.h"
#include "core/session/retained_evaluation.h"
#include "core/session/session.h"
#include "protocol/net/json.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/live/live_controls.h"
#include "support/alive/evaluation_packet.h"
#include "support/alive/host_frame.h"
#include "support/alive/log_files.h"
#include "support/alive/time_units.h"
#include <caliper/live_net.h>

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace caliper_alive;
using namespace alive_test;

namespace {

struct EvaluationCatalog : caliper_builder::CatalogDataSource {
    std::map<std::string, caliper_builder::ServedData> views;
    std::uint64_t generation(const std::string& id) override {
        const auto it = views.find(id);
        return it == views.end() ? 0 : it->second.generation;
    }
    caliper_builder::ServedData read(const std::string& id, const caliper_builder::ServedRequest&) override {
        const auto it = views.find(id);
        return it == views.end() ? caliper_builder::ServedData{} : it->second;
    }
    void put(const std::string& id, caliper_builder::TensorData tensor, std::int64_t step) {
        auto& data = views[id];
        ++data.generation;
        data.step = step;
        data.tensor = std::move(tensor);
    }
};

}  // namespace

TEST_CASE("alive freshness: VictoriaMetrics update-rhythm rule and all four STATUS.md cases") {
    // Part A: VictoriaMetrics getScrapeInterval (0.6 quantile of last 20 positive step intervals).
    CHECK(estimate_step_interval({}, 1) == 1);
    CHECK(estimate_step_interval({85}, 5) == 5);
    CHECK(estimate_step_interval({2, 4, 6, 8, 10}, 1) == 2);
    CHECK(estimate_step_interval({0, 1, 2, 4, 6, 8}, 1) == 2);

    // One outlier stall does not poison the 0.6 quantile of 20 intervals.
    std::vector<std::int64_t> with_outlier = {0};
    for (int i = 0; i < 19; ++i) {
        with_outlier.push_back(with_outlier.back() + 2);
    }
    with_outlier.push_back(with_outlier.back() + 40);
    CHECK(estimate_step_interval(with_outlier, 1) == 2);

    // Sliding window uses only the last 20 positive intervals.
    std::vector<std::int64_t> shifted_rhythm = {0};
    for (int i = 0; i < 10; ++i) {
        shifted_rhythm.push_back(shifted_rhythm.back() + 10);
    }
    for (int i = 0; i < 20; ++i) {
        shifted_rhythm.push_back(shifted_rhythm.back() + 3);
    }
    CHECK(estimate_step_interval(shifted_rhythm, 1) == 3);

    // Coalesced wire updates subdivide step span across updates_delta, including bursts > 20 updates.
    {
        FreshnessTracker coalesced;
        const std::int64_t t0 = 1'765'000'200LL * kNsPerSec;
        coalesced.observe_stamp("live:robust.natural", ViewStamp{4, t0}, t0, 1);
        coalesced.observe_stamp("live:robust.natural", ViewStamp{10, t0 + kNsPerSec}, t0 + kNsPerSec, 3);
        const ViewFreshness cf =
            coalesced.evaluate("live:robust.natural", t0 + kNsPerSec, FreshnessRunContext{true, false, 13});
        CHECK(cf.expected_cadence == 2);
        CHECK_FALSE(cf.is_behind);  // 13 - 10 = 3 <= 2 * 2 = 4
        CHECK(coalesced.evaluate("live:robust.natural", t0 + 2 * kNsPerSec, FreshnessRunContext{true, false, 15})
                  .is_behind);  // 15 - 10 = 5 > 4

        // Burst of 77 per-step updates in one UI frame (step 213 -> 290, updates_delta = 77) must keep cadence 1.
        coalesced.observe_stamp("live:conv1.filters", ViewStamp{213, t0}, t0, 1);
        coalesced.observe_stamp("live:conv1.filters", ViewStamp{290, t0 + kNsPerSec}, t0 + kNsPerSec, 77);
        const ViewFreshness burst_f =
            coalesced.evaluate("live:conv1.filters", t0 + kNsPerSec, FreshnessRunContext{true, false, 290});
        CHECK(burst_f.expected_cadence == 1);
        CHECK_FALSE(coalesced.evaluate("live:conv1.filters", t0 + kNsPerSec, FreshnessRunContext{true, false, 292})
                        .is_behind);
        CHECK(coalesced.evaluate("live:conv1.filters", t0 + 2 * kNsPerSec, FreshnessRunContext{true, false, 293})
                  .is_behind);

        // observe_step_history preserves all 20 loaded intervals even if stamp.step lags steps.back() by 1.
        coalesced.observe_stamp("live:series_lag", ViewStamp{39, t0}, t0, 1);
        std::vector<std::int64_t> hist_steps;
        for (std::int64_t s = 0; s <= 40; s += 2) hist_steps.push_back(s);
        coalesced.observe_step_history("live:series_lag", hist_steps);
        const ViewFreshness lag_f =
            coalesced.evaluate("live:series_lag", t0, FreshnessRunContext{true, false, 42});
        CHECK(lag_f.expected_cadence == 2);
        CHECK_FALSE(lag_f.is_behind);

        // Extreme INT64_MIN + 1 .. INT64_MAX boundaries never overflow under UBSan.
        coalesced.observe_stamp(
            "live:extreme", ViewStamp{std::numeric_limits<std::int64_t>::min() + 1, t0}, t0, 1);
        coalesced.observe_stamp(
            "live:extreme", ViewStamp{std::numeric_limits<std::int64_t>::max(), t0 + kNsPerSec}, t0 + kNsPerSec, 4);
        const ViewFreshness ext_f = coalesced.evaluate(
            "live:extreme", t0 + kNsPerSec, FreshnessRunContext{true, false, std::numeric_limits<std::int64_t>::max()});
        CHECK(ext_f.has_data);
        CHECK_FALSE(ext_f.is_behind);
    }

    // Direct RunControls::eval_in_flight_request check on live_controls.h.
    {
        struct FakeEvalSource final : caliper_live::Source {
            uint32_t next_id = 41;
            std::optional<uint64_t> step;
            std::vector<caliper_live::ControlReply> replies;
            bool refuse = false;
            std::string label() const override { return "fake"; }
            std::string script() const override { return "mnist.py"; }
            uint64_t start_unix_ms() const override { return 1000; }
            int32_t producer_pid() const override { return 1234; }
            bool producer_alive() override { return true; }
            bool sync(std::vector<caliper_live::SourceView>*) override { return false; }
            bool take(uint64_t, uint64_t, caliper_live::Snapshot*) override { return false; }
            void release_prev(uint64_t) override {}
            void unclaim(uint64_t) override {}
            void drew(uint64_t, uint64_t, uint64_t) override {}
            uint64_t producer_dropped(uint64_t) override { return 0; }
            void heartbeat() override {}
            bool supports_interpretation() override { return true; }
            bool controls(caliper_live::Controls* out) override {
                if (!step) return false;
                out->has_step = true;
                out->step = *step;
                return true;
            }
            std::vector<caliper_live::ControlReply> take_control_replies() override {
                std::vector<caliper_live::ControlReply> next;
                next.swap(replies);
                return next;
            }
            uint32_t send_control(const std::string&, const std::string&, const caliper_net::Json&, uint32_t,
                                  std::string*) override {
                return refuse ? 0 : next_id++;
            }
        };
        FakeEvalSource fake_src;
        caliper_live::RunControls rc;
        rc.update(&fake_src, 1'000'000ULL);
        CHECK(rc.eval_in_flight_request("owned:lane123") == nullptr);

        caliper_net::Json params = caliper_net::Json::object();
        params.set("reply", "scores");
        caliper_net::Json chunks = caliper_net::Json::array();
        chunks.push("AAAAAA==");
        params.set("data_b64", chunks);
        caliper_net::Json shape = caliper_net::Json::array();
        shape.push(1);
        shape.push(1);
        params.set("shape", shape);

        fake_src.step = 7;
        const caliper_net::Json sent = rc.interpret("run.eval", params, 0);
        CHECK(sent.find("error") == nullptr);
        const auto* scores = rc.eval_in_flight_request("");
        REQUIRE(scores);
        CHECK(scores->id == 41u);
        CHECK(scores->step == 7);
        CHECK(scores->updates("live:eval.reply", "live:eval.reply"));
        CHECK_FALSE(scores->updates("live:eval.output", "live:eval.output"));

        REQUIRE(rc.interpret("run.eval", params, 0).find("error") == nullptr);
        auto full_params = params;
        full_params.set("reply", "full");
        REQUIRE(rc.interpret("run.eval", full_params, 0).find("error") == nullptr);
        CHECK(rc.eval_in_flight_request("")->id == 41u);

        caliper_live::ControlReply reply;
        reply.request_id = 41;
        reply.op = CALIPER_NET_OP_INTERPRET;
        reply.status = CALIPER_NET_STATUS_OK;
        fake_src.replies.push_back(reply);
        fake_src.step = 12;
        rc.update(&fake_src, 1'000'000ULL);
        const auto* full = rc.eval_in_flight_request("");
        REQUIRE(full);
        CHECK(full->id == 42u);
        CHECK(full->step == 12);
        CHECK(full->updates("live:eval.output", "live:eval.output"));
        CHECK(full->updates("live:eval.single.input", "live:eval.single.input"));
        CHECK_FALSE(full->updates("live:eval.reply", "live:eval.reply"));
        CHECK_FALSE(full->updates("live:eval.single.occlusion", "live:eval.own1.stroke"));

        const auto successor = rc.interpret("run.eval", params, 0);
        const auto* successor_id = successor.find("request_id");
        uint64_t alias = 0;
        REQUIRE(successor_id != nullptr);
        REQUIRE(successor_id->get_u64(&alias));
        CHECK(rc.eval_in_flight_request("")->id == 42u);
        fake_src.refuse = true;
        reply.request_id = 42;
        reply.status = CALIPER_NET_STATUS_ERROR;
        fake_src.replies.push_back(reply);
        rc.update(&fake_src, 1'000'000ULL);
        CHECK(rc.eval_in_flight_request("") == nullptr);
        CHECK(rc.interpret("run.eval", caliper_net::Json::object(), static_cast<uint32_t>(alias)).find("error") != nullptr);
        CHECK(rc.interpret("run.eval", params, 0).find("error") != nullptr);
        CHECK(rc.eval_in_flight_request("") == nullptr);
        fake_src.refuse = false;

        fake_src.step.reset();
        params.set("key", "lane123");
        REQUIRE(rc.interpret("run.eval", params, 0).find("error") == nullptr);
        const auto* keyed = rc.eval_in_flight_request("lane123");
        REQUIRE(keyed);
        CHECK_FALSE(keyed->step.has_value());
        CHECK(keyed->updates("live:eval.reply.lane123", "live:eval.reply.lane123"));
        params.set("eval_id", "0123456789abcdef0123456789abcdef");
        REQUIRE(rc.interpret("run.eval", params, 0).find("error") == nullptr);
        const auto* owned = rc.eval_in_flight_request("owned:lane123");
        REQUIRE(owned);
        CHECK(owned->updates("live:eval.reply.lane123", "live:eval.owned.lane123"));
        CHECK_FALSE(owned->updates("live:eval.output", "live:eval.owned.lane123"));
        CHECK(rc.eval_in_flight_request("owned:other") == nullptr);
        const caliper_live::RunControls::EvalDispatch occlusion{99, std::nullopt, false, true, true};
        CHECK(occlusion.updates("live:eval.single.occlusion", "live:eval.own1.stroke"));
        CHECK_FALSE(occlusion.updates("live:eval.reply", "live:eval.own1.stroke"));
        rc.reset();
        CHECK(rc.eval_in_flight_request("owned:lane123") == nullptr);
    }

    // Part B: End-to-end Session + AliveHost verification of all four STATUS.md cases.
    AliveHost& host = alive_host();
    host.reset();

    const fs::path ws = fresh_test_dir("alive_freshness_four_cases");
    write_bytes(ws / "caliper.toml",
                "[workspace]\n"
                "title = \"MNIST Freshness Cases\"\n");

    auto write_saved_instrument = [&](const std::string& id,
                                      const std::string& manifest_slug,
                                      const std::string& title,
                                      const std::string& blueprint_toml) {
        write_bytes(ws / "instruments" / id / (id + ".caliper.toml"),
                    "[instrument]\n"
                    "id = \"ai.caliperapp." + manifest_slug + "\"\n"
                    "name = \"" + title + "\"\n"
                    "version = \"0.1.0\"\n"
                    "summary = \"Freshness test instrument.\"\n"
                    "kind = \"blueprint\"\n"
                    "blueprint = \"" + id + ".blueprint.toml\"\n");
        write_bytes(ws / "instruments" / id / (id + ".blueprint.toml"), blueprint_toml);
    };

    // Case 1 blueprint: Decision Boundary (WGSL program probe_digit_meta with limits.every = 5).
    write_saved_instrument(
        "decision_boundary",
        "decision-boundary",
        "Decision Boundary",
        "caliper_blueprint = 4\n"
        "[instrument]\n"
        "title = \"Decision Boundary\"\n"
        "[[source]]\n"
        "id = \"digit_bank\"\n"
        "catalog = \"live:program.probe_digit_bank\"\n"
        "history = 0\n"
        "[[source]]\n"
        "id = \"digit_meta\"\n"
        "catalog = \"live:program.probe_digit_meta\"\n"
        "[[source]]\n"
        "id = \"retained_digit_meta\"\n"
        "from = \"digit_meta\"\n"
        "transform = [{ op = \"window\", steps = 1 }, { op = \"slice\", axis = 0, index = 0 }]\n"
        "[[source]]\n"
        "id = \"eval_result\"\n"
        "catalog = \"live:eval.classification\"\n"
        "[[source]]\n"
        "id = \"train_accuracy\"\n"
        "catalog = \"live:accuracy\"\n"
        "history = 4096\n"
        "[[source]]\n"
        "id = \"train_loss\"\n"
        "catalog = \"live:loss\"\n"
        "history = 4096\n"
        "[[panel]]\n"
        "id = \"morph_stage\"\n"
        "primitive = \"series\"\n"
        "title = \"Decision Boundary\"\n"
        "bind = { y = [\"digit_bank\", \"eval_result\", \"retained_digit_meta\"] }\n"
        "[[panel]]\n"
        "id = \"digit_selector\"\n"
        "primitive = \"series\"\n"
        "title = \"Test Digits A -> B\"\n"
        "bind = { y = [\"train_accuracy\", \"digit_bank\", \"train_loss\", \"retained_digit_meta\"] }\n"
        "[[program]]\n"
        "id = \"probe_digit_bank\"\n"
        "inputs = [{ source = \"live:probe.images\", var = \"images\" }]\n"
        "output = { kind = \"tensor\", shape = [8] }\n"
        "limits = { every = 20, memory_mb = 16, time_ms = 5.0 }\n"
        "workgroups = [1, 1, 1]\n"
        "wgsl = \"@group(0) @binding(0) var<storage, read> images: array<f32>; @group(0) @binding(1) var<storage, read_write> out: array<f32>; @compute @workgroup_size(8) fn m(@builtin(global_invocation_id) g: vec3<u32>) { out[g.x] = images[g.x]; }\"\n"
        "[[program]]\n"
        "id = \"probe_digit_meta\"\n"
        "inputs = [{ source = \"live:probe.logits\", var = \"logits\" }]\n"
        "output = { kind = \"tensor\", shape = [8] }\n"
        "limits = { every = 5, memory_mb = 16, time_ms = 5.0 }\n"
        "workgroups = [1, 1, 1]\n"
        "wgsl = \"@group(0) @binding(0) var<storage, read> logits: array<f32>; @group(0) @binding(1) var<storage, read_write> out: array<f32>; @compute @workgroup_size(8) fn m(@builtin(global_invocation_id) g: vec3<u32>) { out[g.x] = logits[g.x]; }\"\n");

    // Case 2 blueprint: Digit Occlusion (active sweep on probe_stage + state-only probe_scores with no bind).
    write_saved_instrument(
        "digit_occlusion",
        "digit-occlusion",
        "Digit Occlusion",
        "caliper_blueprint = 4\n"
        "[instrument]\n"
        "title = \"Digit Occlusion\"\n"
        "[[source]]\n"
        "id = \"labels\"\n"
        "catalog = \"live:program.probe_labels\"\n"
        "history = 0\n"
        "[[source]]\n"
        "id = \"images_0\"\n"
        "catalog = \"live:program.probe_images_0\"\n"
        "history = 0\n"
        "[[source]]\n"
        "id = \"eval_result\"\n"
        "catalog = \"live:eval.classification\"\n"
        "[[source]]\n"
        "id = \"loss\"\n"
        "catalog = \"live:loss\"\n"
        "history = 4096\n"
        "[[state]]\n"
        "id = \"gain\"\n"
        "title = \"Gain\"\n"
        "type = \"number\"\n"
        "default = 1.0\n"
        "min = 0.0\n"
        "max = 4.0\n"
        "[[panel]]\n"
        "id = \"probe_stage\"\n"
        "primitive = \"series\"\n"
        "title = \"Digit Probe\"\n"
        "bind = { y = [\"loss\", \"images_0\", \"labels\", \"eval_result\"] }\n"
        "[[panel]]\n"
        "id = \"probe_scores\"\n"
        "primitive = \"ui\"\n"
        "title = \"Scores And Measures\"\n"
        "[[piece]]\n"
        "name = \"gain_inspector\"\n"
        "version = 1\n"
        "description = \"Inline Luau UI piece fixture.\"\n"
        "[[piece.params]]\n"
        "name = \"scale\"\n"
        "type = \"f32\"\n"
        "default = 1.0\n"
        "min = 0.0\n"
        "max = 4.0\n"
        "[piece.ui]\n"
        "frame_ms = 4.0\n"
        "[piece.files]\n"
        "ui = '''\n"
        "--!strict\n"
        "local function draw(ctx: UiContext): ()\n"
        "    local raw_gain: any = state.get(\"gain\")\n"
        "    local gain: number = if type(raw_gain) == \"number\" then raw_gain else (params.get(\"scale\") or 1.0)\n"
        "    local next_gain, changed = ui.slider(\"Gain\", gain, 0.0, 4.0)\n"
        "    if changed then\n"
        "        state.set(\"gain\", next_gain)\n"
        "    end\n"
        "    ui.text_mono(string.format(\"gain=%.2f (%.0fx%.0f)\", gain, ctx.width, ctx.height))\n"
        "end\n"
        "return { draw = draw }\n"
        "'''\n"
        "[[program]]\n"
        "id = \"probe_scores_ui\"\n"
        "title = \"Scores And Measures\"\n"
        "piece = { name = \"gain_inspector\", version = 1, from = \"inline\", hash = \"sha256:31363f30efea75b3d5b0b7995b41b6c85bf3a708c97a5922f78aba923c4c8f50\" }\n"
        "panel = \"probe_scores\"\n"
        "params = { scale = 1.0 }\n");

    // Case 3 blueprint: Spatial Robustness (eval.reply.landscape/scan/grid + 2-step robust.* series).
    write_saved_instrument(
        "spatial_robustness",
        "spatial-robustness",
        "Spatial Robustness",
        "caliper_blueprint = 4\n"
        "[instrument]\n"
        "title = \"Spatial Robustness\"\n"
        "[[source]]\n"
        "id = \"eval_reply_scan\"\n"
        "catalog = \"live:eval.reply.scan\"\n"
        "[[source]]\n"
        "id = \"eval_reply_landscape\"\n"
        "catalog = \"live:eval.reply.landscape\"\n"
        "[[source]]\n"
        "id = \"eval_reply_grid\"\n"
        "catalog = \"live:eval.reply.grid\"\n"
        "[[source]]\n"
        "id = \"robust_draws\"\n"
        "catalog = \"live:program.robust_draws\"\n"
        "history = 1024\n"
        "[[source]]\n"
        "id = \"robust_natural\"\n"
        "catalog = \"live:robust.natural\"\n"
        "history = 4096\n"
        "[[source]]\n"
        "id = \"robust_random\"\n"
        "catalog = \"live:robust.random\"\n"
        "history = 4096\n"
        "[[source]]\n"
        "id = \"robust_worst\"\n"
        "catalog = \"live:robust.worst10\"\n"
        "history = 4096\n"
        "[[source]]\n"
        "id = \"images_0\"\n"
        "catalog = \"live:program.probe_images_0\"\n"
        "history = 0\n"
        "[[panel]]\n"
        "id = \"landscape\"\n"
        "primitive = \"series\"\n"
        "title = \"Spatial Robustness\"\n"
        "bind = { y = [\"images_0\", \"eval_reply_landscape\", \"robust_draws\"] }\n"
        "[[panel]]\n"
        "id = \"probe_scores\"\n"
        "primitive = \"series\"\n"
        "title = \"Scores And Measures\"\n"
        "bind = { y = [\"images_0\", \"eval_reply_scan\", \"eval_reply_grid\"] }\n"
        "[[panel]]\n"
        "id = \"robustness_chart\"\n"
        "primitive = \"series\"\n"
        "title = \"Accuracy Over Training\"\n"
        "bind = { y = [\"robust_natural\", \"robust_random\", \"robust_worst\"] }\n");

    // Case 4 blueprint: Stroke Evidence (on-demand eval.single.* across 5 panels + conv1.filters on pool_inspector).
    write_saved_instrument(
        "stroke_evidence",
        "stroke-evidence",
        "Stroke Evidence",
        "caliper_blueprint = 4\n"
        "[instrument]\n"
        "title = \"Stroke Evidence\"\n"
        "[[source]]\n"
        "id = \"eval_input\"\n"
        "catalog = \"live:eval.single.input\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"eval_result\"\n"
        "catalog = \"live:eval.single.classification\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"eval_conv1\"\n"
        "catalog = \"live:eval.single.conv1.act\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"eval_fc1\"\n"
        "catalog = \"live:eval.single.dropout2.act\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"eval_probs\"\n"
        "catalog = \"live:eval.single.probs\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"eval_reply\"\n"
        "catalog = \"live:eval.reply.evidence\"\n"
        "history = 64\n"
        "[[source]]\n"
        "id = \"conv1_filters\"\n"
        "catalog = \"live:conv1.filters\"\n"
        "[[panel]]\n"
        "id = \"draw_pad\"\n"
        "primitive = \"series\"\n"
        "title = \"Digit Canvas\"\n"
        "bind = { y = [\"eval_input\", \"eval_probs\", \"eval_result\"] }\n"
        "[[panel]]\n"
        "id = \"conv_layers\"\n"
        "primitive = \"series\"\n"
        "title = \"Convolutional Layers\"\n"
        "bind = { y = [\"eval_conv1\", \"eval_probs\", \"eval_result\"] }\n"
        "[[panel]]\n"
        "id = \"pool_inspector\"\n"
        "primitive = \"series\"\n"
        "title = \"MaxPool & Channel Detail\"\n"
        "bind = { y = [\"conv1_filters\", \"eval_conv1\", \"eval_probs\", \"eval_result\"] }\n"
        "[[panel]]\n"
        "id = \"dense_layers\"\n"
        "primitive = \"series\"\n"
        "title = \"Dense Layers & Profile\"\n"
        "bind = { y = [\"eval_conv1\", \"eval_fc1\", \"eval_probs\", \"eval_result\"] }\n"
        "[[panel]]\n"
        "id = \"evidence\"\n"
        "primitive = \"series\"\n"
        "title = \"Stroke Evidence\"\n"
        "bind = { y = [\"eval_result\", \"eval_reply\"] }\n");

    caliper_builder::SessionOptions sess_opts;
    sess_opts.scope_instrument_evaluations = true;
    auto opened_ws = caliper_builder::Session::open(caliper_ui::luau_checks(), ws.string(), sess_opts);
    REQUIRE_MESSAGE(opened_ws.error.ok(), opened_ws.error.code << ": " << opened_ws.error.message);
    std::unique_ptr<caliper_builder::Session> session = std::move(opened_ws.session);
    const auto evaluations = std::make_shared<EvaluationCatalog>();
    REQUIRE(session->data_sources().set(caliper_builder::CatalogKind::live, evaluations));

    auto open_instrument = [&](const std::string& id) {
        caliper_builder::CommandInvocation inv;
        inv.name = "instrument.open";
        inv.args = {{"id", id}};
        inv.origin = caliper_builder::CommandOrigin::ui;
        const auto res = session->invoke(std::move(inv));
        REQUIRE_MESSAGE(res.ok, res.error.code << ": " << res.error.message);
        REQUIRE(session->displayed_open_blueprint().has_value());
    };

    auto strip_live = [](std::string_view wire_cat) -> std::string {
        constexpr std::string_view kPrefix = "live:";
        if (wire_cat.rfind(kPrefix, 0) == 0) return std::string(wire_cat.substr(kPrefix.size()));
        return std::string(wire_cat);
    };

    auto eval_lane_key = [](std::string_view wire_cat) -> std::string {
        if (wire_cat.rfind(caliper_builder::kOwnedEvalPrefix, 0) == 0) {
            return "owned:" + std::string(wire_cat.substr(caliper_builder::kOwnedEvalPrefix.size()));
        }
        if (wire_cat.rfind(caliper_builder::kOwnedSingleEvalPrefix, 0) == 0) {
            return "owned:" + std::string(wire_cat.substr(caliper_builder::kOwnedSingleEvalPrefix.size()));
        }
        return std::string();
    };

    AliveHostFrameInput in;
    in.steady_now_ns = 50 * kNsPerSec;
    in.wall_now_ns = 1'765'500'000LL * kNsPerSec;
    in.renderer_name = "metal";
    in.managed_run_id = "mnist-freshness-1";
    in.managed_run_state = "running";
    in.attached = true;
    in.producer_alive = true;
    in.live_session = "sess-freshness-1";
    in.live_run_state = "running";
    in.session = session.get();
    session->history().select_run(in.live_session);

    // ---- Case 1: Decision Boundary (limits.every = 5) ----
    open_instrument("decision_boundary");
    {
        const auto open_bp = session->displayed_open_blueprint();
        REQUIRE(open_bp.has_value());
        const auto& bp = open_bp->blueprint;
        const auto* eval_src = bp.find_source("eval_result");
        REQUIRE(eval_src != nullptr);
        REQUIRE(!eval_src->evaluation_catalog.empty());
        const std::string eval_wire = strip_live(eval_src->evaluation_catalog);

        // First pass of probe_digit_meta at step 85; steps 86..95 are within 2 * 5 = 10 steps -> NOT behind.
        for (std::int64_t s = 85; s <= 95; ++s) {
            in.steady_now_ns += 100 * kNsPerMs;
            if (s > 85) in.wall_now_ns += 400 * kNsPerMs;
            in.live_step = s;
            in.live_views = {
                ObservedLiveView{"loss", static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{"accuracy", static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{"program.probe_digit_bank", 1, 80, 0, std::nullopt},
                ObservedLiveView{"program.probe_digit_meta", 1, 85, 0, std::nullopt},
                ObservedLiveView{eval_wire, 1, 85, 0, std::nullopt},
            };
            turn(host, in);

            const auto sel = query_panel_header_freshness("digit_selector");
            const auto stg = query_panel_header_freshness("morph_stage");
            REQUIRE(sel.has_value());
            REQUIRE(stg.has_value());
            CHECK_FALSE(sel->is_behind);
            CHECK(sel->age_text.empty());
            CHECK_FALSE(stg->is_behind);
            CHECK(stg->age_text.empty());
        }

        // At step 96 while probe_digit_meta is still stuck at 85 (gap 11 > 10), both panels turn gold.
        in.steady_now_ns += 100 * kNsPerMs;
        in.wall_now_ns += 400 * kNsPerMs;
        in.live_step = 96;
        in.live_views[0].step = 96;
        in.live_views[0].updates = 96;
        in.live_views[1].step = 96;
        in.live_views[1].updates = 96;
        turn(host, in);
        {
            const auto sel = query_panel_header_freshness("digit_selector");
            const auto stg = query_panel_header_freshness("morph_stage");
            REQUIRE(sel.has_value());
            REQUIRE(stg.has_value());
            CHECK(sel->is_behind);
            CHECK(sel->step_text == "step 85");
            CHECK(!sel->age_text.empty());
            CHECK(stg->is_behind);
            CHECK(stg->step_text == "step 85");
            CHECK(!stg->age_text.empty());
        }

        // Next pass of probe_digit_meta at step 96 clears behind immediately; two regular every = 5 passes
        // at steps 101 and 106 restore the empirical 5-step rhythm ({85, 96, 101, 106} -> q0.6 = 5).
        in.steady_now_ns += 50 * kNsPerMs;
        in.wall_now_ns += 50 * kNsPerMs;
        in.live_views[3].step = 96;
        in.live_views[3].updates = 2;
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("digit_selector")->is_behind);
        CHECK_FALSE(query_panel_header_freshness("morph_stage")->is_behind);

        for (std::int64_t reg_s : {101LL, 106LL}) {
            in.steady_now_ns += 100 * kNsPerMs;
            in.wall_now_ns += 100 * kNsPerMs;
            in.live_step = reg_s;
            in.live_views[0].step = reg_s;
            in.live_views[0].updates = static_cast<std::uint64_t>(reg_s);
            in.live_views[1].step = reg_s;
            in.live_views[1].updates = static_cast<std::uint64_t>(reg_s);
            in.live_views[3].step = reg_s;
            in.live_views[3].updates += 1;
            turn(host, in);
        }

        // Runtime ProgramStatus::every override (e.g. script scaled cadence to every = 8):
        // trailing by 15 steps (121 - 106 <= 2 * 8 = 16) stays healthy; +17 steps (123 - 106) turns gold.
        caliper_builder::ProgramStatus ps_meta;
        ps_meta.id = "probe_digit_meta";
        ps_meta.state = "running";
        ps_meta.every_min = 5;
        ps_meta.every = 8;
        in.program_statuses = {ps_meta};
        in.live_step = 121;
        in.live_views[0].step = 121;
        in.live_views[0].updates = 121;
        in.live_views[1].step = 121;
        in.live_views[1].updates = 121;
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("digit_selector")->is_behind);

        in.wall_now_ns += 2 * kNsPerSec;
        in.live_step = 123;  // 123 - 106 = 17 > 16
        in.live_views[0].step = 123;
        in.live_views[0].updates = 123;
        in.live_views[1].step = 123;
        in.live_views[1].updates = 123;
        turn(host, in);
        CHECK(query_panel_header_freshness("digit_selector")->is_behind);

        // Pause and resume across AliveHost::sync must preserve frozen age without dual-stamp reset.
        const std::int64_t t_before_pause = in.wall_now_ns;
        const auto pre_pause_age = query_panel_header_freshness("digit_selector")->age_text;
        CHECK(!pre_pause_age.empty());
        in.live_run_state = "paused";
        turn(host, in);
        in.wall_now_ns = t_before_pause + 45 * kNsPerSec;
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("digit_selector")->is_behind);
        CHECK(query_panel_header_freshness("digit_selector")->age_text.empty());

        in.live_run_state = "running";
        turn(host, in);
        turn(host, in);  // Second consecutive frame verifies zero dual-stamp ping-pong!
        CHECK(query_panel_header_freshness("digit_selector")->is_behind);
        CHECK(query_panel_header_freshness("digit_selector")->age_text == pre_pause_age);
        in.program_statuses.clear();

        // Announced unreceived view (updates == 0, step == kStampAbsent) never gets a false stamp,
        // while a stepless live view (updates > 0, step == kStampAbsent) advances to run_step on each update.
        in.live_views.push_back(ObservedLiveView{"unreceived.tensor", 0, kStampAbsent, 0, std::nullopt});
        in.live_views.push_back(ObservedLiveView{"stepless.tensor", 1, kStampAbsent, 0, std::nullopt});
        in.live_step = 124;
        turn(host, in);
        CHECK_FALSE(host.freshness().evaluate("live:unreceived.tensor", in.wall_now_ns).has_data);
        CHECK(host.freshness().evaluate("live:stepless.tensor", in.wall_now_ns).step == 124);

        in.live_step = 128;
        in.live_views.back().updates = 2;
        turn(host, in);
        CHECK_FALSE(host.freshness().evaluate("live:unreceived.tensor", in.wall_now_ns).has_data);
        const ViewFreshness stepless_f = host.freshness().evaluate(
            "live:stepless.tensor", in.wall_now_ns, FreshnessRunContext{true, false, 128});
        CHECK(stepless_f.step == 128);
        CHECK_FALSE(stepless_f.is_behind);
    }

    // ---- Case 3 first, then Case 2: also proves switching from Spatial Robustness (bound probe_scores)
    //      to Digit Occlusion (state-only probe_scores with empty bind) leaves zero stale gold/stamps! ----
    open_instrument("spatial_robustness");
    {
        const auto open_bp = session->displayed_open_blueprint();
        REQUIRE(open_bp.has_value());
        const auto& bp = open_bp->blueprint;
        const auto* land_src = bp.find_source("eval_reply_landscape");
        const auto* scan_src = bp.find_source("eval_reply_scan");
        const auto* grid_src = bp.find_source("eval_reply_grid");
        REQUIRE(land_src != nullptr);
        REQUIRE(scan_src != nullptr);
        REQUIRE(grid_src != nullptr);
        const std::string land_wire = strip_live(land_src->evaluation_catalog);
        const std::string scan_wire = strip_live(scan_src->evaluation_catalog);
        const std::string grid_wire = strip_live(grid_src->evaluation_catalog);

        // Feed --probe-every 2 steps 190..200 on robust.*, then step 201 where eval.reply.landscape
        // advances run_step to 201 while robust.* sits at 200 (the exact STATUS.md Case 3 scenario).
        std::uint64_t rob_updates = 0;
        for (std::int64_t s = 190; s <= 200; s += 2) {
            ++rob_updates;
            in.steady_now_ns += 100 * kNsPerMs;
            in.wall_now_ns += 200 * kNsPerMs;
            in.live_step = s;
            evaluations->put(land_src->evaluation_catalog, evaluation_packet('a', s, false, {"reply"}), s);
            evaluations->put(scan_src->evaluation_catalog, evaluation_packet('b', s, false, {"reply"}), s);
            evaluations->put(grid_src->evaluation_catalog, evaluation_packet('c', 198, false, {"reply"}), 198);
            in.live_views = {
                ObservedLiveView{"program.probe_images_0", 1, 180, 0, std::nullopt},
                ObservedLiveView{"program.robust_draws", static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{"robust.natural", rob_updates, s, 0, std::nullopt},
                ObservedLiveView{"robust.random", rob_updates, s, 0, std::nullopt},
                ObservedLiveView{"robust.worst10", rob_updates, s, 0, std::nullopt},
                ObservedLiveView{land_wire, static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{scan_wire, static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{grid_wire, 1, 198, 0, std::nullopt},
            };
            turn(host, in);
        }

        const std::int64_t t_at_200 = in.wall_now_ns;
        in.steady_now_ns += 100 * kNsPerMs;
        in.wall_now_ns = t_at_200 + 200 * kNsPerMs;
        in.live_step = 201;
        evaluations->put(land_src->evaluation_catalog, evaluation_packet('a', 201, false, {"reply"}), 201);
        evaluations->put(scan_src->evaluation_catalog, evaluation_packet('b', 201, false, {"reply"}), 201);
        in.live_views[1].step = 201;
        in.live_views[1].updates = 201;
        in.live_views[5].step = 201;
        in.live_views[5].updates = 201;
        in.live_views[6].step = 201;
        in.live_views[6].updates = 201;
        turn(host, in);

        const auto land_f = query_panel_header_freshness("landscape");
        const auto scores_f = query_panel_header_freshness("probe_scores");
        const auto chart_f = query_panel_header_freshness("robustness_chart");
        REQUIRE(land_f.has_value());
        REQUIRE(scores_f.has_value());
        REQUIRE(chart_f.has_value());
        CHECK_FALSE(land_f->is_behind);
        CHECK_FALSE(scores_f->is_behind);
        CHECK(scores_f->step_text == "step 201");
        CHECK_FALSE(chart_f->is_behind);  // 201 - 200 = 1 <= 2 * 2 = 4 -> NOT behind!
        CHECK(chart_f->step_text == "step 200");
        CHECK(chart_f->age_text.empty());

        // Real stall on robust.*: training advances to step 205 (gap 5 > 4) 3 s after step 200.
        in.steady_now_ns += 3 * kNsPerSec;
        in.wall_now_ns = t_at_200 + 3 * kNsPerSec;
        in.live_step = 205;
        in.live_views[1].step = 205;
        in.live_views[1].updates = 205;
        in.live_views[5].step = 205;
        in.live_views[5].updates = 205;
        in.live_views[6].step = 205;
        in.live_views[6].updates = 205;
        turn(host, in);
        {
            const auto stalled_chart = query_panel_header_freshness("robustness_chart");
            REQUIRE(stalled_chart.has_value());
            CHECK(stalled_chart->is_behind);
            CHECK(stalled_chart->step_text == "step 200");
            CHECK(stalled_chart->age_text == "updated 3 s ago");
            CHECK_FALSE(query_panel_header_freshness("landscape")->is_behind);
        }

        // Recovery at step 206 clears gold and age text immediately.
        ++rob_updates;
        in.steady_now_ns += 200 * kNsPerMs;
        in.wall_now_ns += 200 * kNsPerMs;
        in.live_step = 206;
        in.live_views[1].step = 206;
        in.live_views[1].updates = 206;
        in.live_views[2].step = 206;
        in.live_views[2].updates = rob_updates;
        in.live_views[3].step = 206;
        in.live_views[3].updates = rob_updates;
        in.live_views[4].step = 206;
        in.live_views[4].updates = rob_updates;
        turn(host, in);
        {
            const auto recovered_chart = query_panel_header_freshness("robustness_chart");
            REQUIRE(recovered_chart.has_value());
            CHECK_FALSE(recovered_chart->is_behind);
            CHECK(recovered_chart->step_text == "step 206");
            CHECK(recovered_chart->age_text.empty());
        }
    }

    // ---- Case 2: Digit Occlusion (active sweep on probe_stage + empty-bind probe_scores) ----
    open_instrument("digit_occlusion");
    {
        const auto open_bp = session->displayed_open_blueprint();
        REQUIRE(open_bp.has_value());
        const auto& bp = open_bp->blueprint;
        const auto* eval_src = bp.find_source("eval_result");
        REQUIRE(eval_src != nullptr);
        const std::string eval_wire = strip_live(eval_src->evaluation_catalog);
        const std::string lane_key = eval_lane_key(eval_src->evaluation_catalog);

        for (std::uint32_t sweep_req = 1; sweep_req <= 4; ++sweep_req) {
            const std::int64_t s = 210 + static_cast<std::int64_t>(sweep_req);
            in.steady_now_ns += 100 * kNsPerMs;
            in.wall_now_ns += 100 * kNsPerMs;
            in.live_step = s;
            in.in_flight_eval_requests = {{lane_key, {sweep_req, std::nullopt, true}}};
            evaluations->put(eval_src->evaluation_catalog, evaluation_packet('d', s, false, {"reply"}), s);
            in.live_views = {
                ObservedLiveView{"loss", static_cast<std::uint64_t>(s), s, 0, std::nullopt},
                ObservedLiveView{"program.probe_images_0", 1, 200, 0, std::nullopt},
                ObservedLiveView{"program.probe_labels", 1, 200, 0, std::nullopt},
                ObservedLiveView{eval_wire, sweep_req, s, 0, std::nullopt},
            };
            turn(host, in);

            const auto stage_f = query_panel_header_freshness("probe_stage");
            REQUIRE(stage_f.has_value());
            CHECK_FALSE(stage_f->is_behind);
            CHECK(stage_f->age_text.empty());
            // State-only probe_scores has empty bind and must NOT inherit Spatial Robustness stamps.
            CHECK_FALSE(query_panel_header_freshness("probe_scores").has_value());
        }
        in.in_flight_eval_requests.clear();
    }

    // ---- Case 4: Stroke Evidence (on-demand eval.single.* idle across 77 training steps + stalled eval) ----
    open_instrument("stroke_evidence");
    {
        const auto open_bp = session->displayed_open_blueprint();
        REQUIRE(open_bp.has_value());
        const auto& bp = open_bp->blueprint;
        const auto* single_src = bp.find_source("eval_input");
        const auto* reply_src = bp.find_source("eval_reply");
        REQUIRE(single_src != nullptr);
        REQUIRE(reply_src != nullptr);
        const std::string single_wire = strip_live(single_src->evaluation_catalog);
        const std::string reply_wire = strip_live(reply_src->evaluation_catalog);
        const std::string single_lane = eval_lane_key(single_src->evaluation_catalog);
        auto full_packet = [](char id, std::int64_t step) {
            return evaluation_packet(id, step, true, {"input", "classification", "conv1.act", "dropout2.act", "probs"});
        };

        // User drew a digit at step 213; training then advances to step 290 while nothing asks for a new eval.
        const std::int64_t t_stroke = in.wall_now_ns + kNsPerSec;
        in.steady_now_ns += kNsPerSec;
        in.wall_now_ns = t_stroke;
        in.live_step = 213;
        in.in_flight_eval_requests.clear();
        evaluations->put(single_src->evaluation_catalog, full_packet('e', 213), 213);
        evaluations->put(reply_src->evaluation_catalog, evaluation_packet('f', 213, false, {"reply"}), 213);
        in.live_views = {
            ObservedLiveView{single_wire, 1, 213, 0, std::nullopt},
            ObservedLiveView{reply_wire, 1, 213, 0, std::nullopt},
            ObservedLiveView{"conv1.filters", 213, 213, 0, std::nullopt},
        };
        turn(host, in);

        in.steady_now_ns += 5 * kNsPerSec;
        in.wall_now_ns = t_stroke + 5 * kNsPerSec;
        in.live_step = 290;
        in.live_views[2].step = 290;
        in.live_views[2].updates = 290;
        turn(host, in);

        for (const char* panel_id : {"draw_pad", "conv_layers", "dense_layers", "evidence"}) {
            const auto pf = query_panel_header_freshness(panel_id);
            REQUIRE(pf.has_value());
            CHECK_FALSE(pf->is_behind);
            CHECK(pf->step_text == "step 213");
            CHECK(pf->age_text.empty());
        }
        {
            const auto pool_f = query_panel_header_freshness("pool_inspector");
            REQUIRE(pool_f.has_value());
            CHECK_FALSE(pool_f->is_behind);
            CHECK(pool_f->step_text == "step 290");
            CHECK(pool_f->age_text.empty());
        }

        // Verify conv1.filters kept cadence 1 across the 77-update burst: if conv1.filters stalls at 290
        // while run_step reaches 293 (gap 3 > 2), pool_inspector turns behind immediately!
        in.wall_now_ns = t_stroke + 6 * kNsPerSec;
        in.live_step = 293;
        turn(host, in);
        CHECK(query_panel_header_freshness("pool_inspector")->is_behind);
        CHECK(query_panel_header_freshness("pool_inspector")->step_text == "step 290");

        // Restore conv1.filters to caught-up step 290 before testing stalled on-demand run.eval.
        in.wall_now_ns = t_stroke + 5 * kNsPerSec;
        in.live_step = 290;
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("pool_inspector")->is_behind);

        // Now user submits a new stroke run.eval (request 77) at step 290 that stalls unanswered past step 293.
        in.in_flight_eval_requests = {{single_lane, {77u, std::nullopt, false, true, true}}};
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("draw_pad")->is_behind);

        in.live_step = 292;
        in.live_views[2].step = 292;
        in.live_views[2].updates = 292;
        turn(host, in);
        CHECK_FALSE(query_panel_header_freshness("draw_pad")->is_behind);  // 292 - 290 = 2 <= 2

        in.steady_now_ns += 2 * kNsPerSec;
        in.wall_now_ns = t_stroke + 7 * kNsPerSec;
        in.live_step = 293;
        in.live_views[2].step = 293;
        in.live_views[2].updates = 293;
        turn(host, in);
        {
            const auto stalled_draw = query_panel_header_freshness("draw_pad");
            REQUIRE(stalled_draw.has_value());
            CHECK(stalled_draw->is_behind);
            CHECK(stalled_draw->step_text == "step 213");
            CHECK(stalled_draw->age_text == "updated 7 s ago");
        }

        // Reply arrives at step 293: behind clears immediately.
        in.in_flight_eval_requests.clear();
        in.live_views[0].step = 293;
        in.live_views[0].updates = 2;
        evaluations->put(single_src->evaluation_catalog, full_packet('a', 293), 293);
        turn(host, in);
        {
            const auto recovered_draw = query_panel_header_freshness("draw_pad");
            REQUIRE(recovered_draw.has_value());
            CHECK_FALSE(recovered_draw->is_behind);
            CHECK(recovered_draw->step_text == "step 293");
            CHECK(recovered_draw->age_text.empty());
        }

        // The public view and raw owned view can advance before the pen accepts a role.
        host.reset();
        in.live_session = "owned-freshness";
        session->history().select_run(in.live_session);
        in.managed_run_id.clear();
        in.managed_run_state.clear();
        in.live_views = {ObservedLiveView{"eval.single.input", 1, 8, 0, std::nullopt}};
        in.live_step = 7;
        evaluations->views.clear();
        const std::string full = single_src->evaluation_catalog;
        const std::string scores = reply_src->evaluation_catalog;
        const auto step7 = full_packet('a', 7);
        const auto reply7 = evaluation_packet('b', 7, false, {"reply"});
        auto& history = session->history();
        history.append_view("live:conv1.filters", 9, step7);
        history.append_view("live:eval.single.input", 9, step7);
        history.append_view(scores, 7, reply7);
        const auto kept = history.kept_steps();
        REQUIRE_FALSE(kept.empty());
        REQUIRE(kept.back() == 9);
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad"));

        // Owned catalog payload is a fallback only when its role can be read.
        evaluations->put(full, evaluation_packet('c', 8, true, {"output"}), 8);
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad"));
        evaluations->views.clear();
        history.append_view(full, 7, step7);
        turn(host, in);
        REQUIRE(host.panel_header_freshness("draw_pad"));
        CHECK(host.panel_header_freshness("draw_pad")->step_text == "step 7");
        evaluations->put(full, step7, 9); // The packed role is still from checkpoint 7.
        turn(host, in);
        REQUIRE(host.panel_header_freshness("draw_pad"));
        CHECK(host.panel_header_freshness("draw_pad")->step_text == "step 7");

        using Accepted = caliper_builder::AcceptedEvaluations;
        Accepted accepted{{full, 64, 0}, {scores, 64, 0}, {}};
        Accepted::Record first{7, 7, std::string(32, 'a'), std::string(32, 'b'), step7, reply7};
        auto current = std::make_shared<const Accepted::Selection>(Accepted::Selection{full, scores, first});
        REQUIRE(accepted.claim(history, history.run(), current));
        evaluations->put(full, full_packet('d', 8), 8); // this packet is not accepted
        in.in_flight_eval_requests = {{single_lane, {91u, 7, false, true, false}}};
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad")->is_behind);
        CHECK(host.heartbeat().step == 7);

        in.live_views[0] = ObservedLiveView{"eval.single.input", 2, 10, 0, std::nullopt};
        history.append_view("live:eval.single.input", 10, step7);
        in.wall_now_ns += 3 * kNsPerSec;
        in.live_step = 9;
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad")->is_behind);
        in.live_step = 10;
        turn(host, in);
        CHECK(host.heartbeat().step == 10);
        const auto behind = host.panel_header_freshness("draw_pad");
        REQUIRE(behind);
        CHECK(behind->is_behind);
        CHECK(behind->step_text == "step 7");
        CHECK(behind->age_text == "updated 3 s ago");

        auto next = first;
        next.full_step = next.scores_step = 8;
        next.full_id = next.scores_id = std::string(32, 'e');
        next.full = full_packet('e', 8);
        next.scores = {};
        current = std::make_shared<const Accepted::Selection>(Accepted::Selection{full, scores, next});
        accepted.accept(history, history.run(), next, current, true);
        turn(host, in);
        const auto advanced = host.panel_header_freshness("draw_pad");
        REQUIRE(advanced);
        CHECK(advanced->step_text == "step 8");
        CHECK(advanced->age_text == "updated 0 s ago");

        // A new attachment to the same run follows its kept steps again.
        auto detached = in;
        detached.attached = detached.producer_alive = false;
        detached.live_session.clear();
        detached.live_run_state.clear();
        detached.live_step.reset();
        detached.live_views.clear();
        turn(host, detached);
        turn(host, in);
        CHECK(host.heartbeat().step == 10);
        REQUIRE(host.panel_header_freshness("draw_pad"));
        CHECK(host.panel_header_freshness("draw_pad")->step_text == "step 8");

        // Another run shows no step of this one while the history still has it.
        auto other = in;
        other.live_session = "sess-freshness-2";
        other.live_step = 2;
        other.live_views.clear();
        turn(host, detached);
        turn(host, other);
        CHECK(host.heartbeat().step == 2);
        CHECK_FALSE(host.panel_header_freshness("draw_pad"));
        turn(host, in);
        CHECK(host.heartbeat().step == 10);
        in.live_step.reset();
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad")->is_behind);
        in.live_step = 10;
        in.live_run_state = "paused";
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad")->is_behind);
        in.live_run_state = "running";
        in.in_flight_eval_requests.clear();
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad")->is_behind);
        REQUIRE(host.panel_header_freshness("pool_inspector"));
        CHECK(host.panel_header_freshness("pool_inspector")->step_text == "step 9");

        current = std::make_shared<const Accepted::Selection>(Accepted::Selection{full, scores, std::nullopt});
        REQUIRE(accepted.claim(history, history.run(), current));
        turn(host, in);
        CHECK_FALSE(host.panel_header_freshness("draw_pad"));
    }

    host.reset();
    session.reset();
    std::error_code ec;
    fs::remove_all(ws, ec);
}
