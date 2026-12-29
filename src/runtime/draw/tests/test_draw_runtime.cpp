// Draw Feed and Resource Integration

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include "support/test_notice.h"

#include "compute/gfx/recording_backend.h"
#include "compute/programs/piece.h"
#include "compute/programs/pieces.h"
#include "compute/programs/program.h"
#include "compute/programs/reference.h"
#include "core/blueprint/blueprint.h"
#include "core/source_gate.h"
#include "runtime/draw/draw_host.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;
namespace gfx = caliper_gfx;

using caliper_test_draw_runtime::Host;
using caliper_test_draw_runtime::Sink;
using caliper_test_draw_runtime::checks;
using caliper_test_draw_runtime::frame;
using caliper_test_draw_runtime::instance_of;
using caliper_test_draw_runtime::version;

TEST_CASE("the draw host gives each panel its programs, packs params and refuses a camera conflict") {
    cs::Blueprint blueprint;
    cs::Program field = instance_of("head_pattern", "attention_field", "pattern");
    field.params["gain"] = 2.0;
    cs::Reference layer;
    layer.kind = cs::Reference::Kind::state;
    layer.target = "layer";
    field.params["layer"] = layer;
    field.params["head"] = 9.0;   // above its max of 3: clamped
    blueprint.programs = {field, instance_of("tower_arcs", "ring_arcs", "tower"),
                     instance_of("tower_field", "attention_field", "tower")};
    blueprint.programs[1].piece->from = cs::PieceFrom::library;
    cd::DrawHost host;
    Sink sink;
    host.set_events(&sink);
    host.set_resolver([](const cs::Blueprint&, const cs::Program& p, cs::Piece* out) {
        *out = p.piece->name == "ring_arcs" ? ex::ring_arcs() : ex::attention_field();
        return cp::Verdict{};
    });
    host.set_evaluate([](const cs::Reference& r) { return r.target == "layer" ? nlohmann::json(1) : nlohmann::json(); });
    host.reconcile(blueprint);

    const std::vector<cd::PanelProgram> pattern = host.feed("pattern")->programs();
    REQUIRE(pattern.size() == 1);
    CHECK(pattern[0].instance.program == "head_pattern");
    CHECK(pattern[0].instance.from == cs::PieceFrom::workspace);
    // DrawHost numbers its programs from 1 << 24, above the ids of the entities (draw_host.h, next_pick_).
    CHECK(pattern[0].pick_id >= (1u << 24));
    const std::vector<cd::PanelProgram> tower = host.feed("tower")->programs();
    REQUIRE(tower.size() == 2);
    CHECK(tower[0].refused.ok());
    CHECK(tower[0].instance.from == cs::PieceFrom::library);
    CHECK(tower[1].refused.code == cp::kProgramCameraConflict);
    CHECK(pattern[0].pick_id != tower[0].pick_id);
    REQUIRE(sink.events.size() == 1);
    CHECK(sink.events[0].fields["program"] == "tower_field");
    CHECK(sink.events[0].fields["change"] == "refused");
    CHECK(sink.events[0].fields["half"] == "draw");
    CHECK(sink.events[0].fields["code"] == cp::kProgramCameraConflict);
    CHECK(host.status().at("tower_field").state == cd::DrawState::refused);

    // The feed gives the runtime its resource at the cursor and the params in the manifest's order.
    const std::vector<float> values = ex::field_pattern();
    int asked = 0;
    host.set_resources([&](const std::string& program, const std::string& resource, std::int64_t cursor,
                           cd::ResourceVersion* out, std::uint64_t* epoch) {
        ++asked;
        CHECK(program == "head_pattern");
        CHECK(resource == "pattern");
        CHECK(cursor == 70);
        *out = version("pattern", values, 64);
        *epoch = 3;
        return true;
    });
    cd::DrawHost::Cursor cursor;
    cursor.step = 70;
    cursor.latest = 90;
    cursor.live = false;
    host.set_cursor(cursor);
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(pattern[0].piece, pattern[0].instance, pattern[0].pick_id).ok());
    cd::FrameInputs in;
    host.feed("pattern")->frame(rt, &in);
    CHECK(asked == 1);
    CHECK(rt.internals().slots[0].step == 64);
    CHECK(in.epoch == 3);
    CHECK(in.cursor_step == 70);
    CHECK(in.latest_step == 90);
    CHECK(!in.live);
    REQUIRE(in.params.size() == 12);
    std::int32_t l = 0, hd = 0;
    float gain = 0;
    std::memcpy(&l, in.params.data(), 4);
    std::memcpy(&hd, in.params.data() + 4, 4);
    std::memcpy(&gain, in.params.data() + 8, 4);
    CHECK(l == 1);
    CHECK(hd == 3);
    CHECK(gain == 2.0f);

    // Its states and warnings reach the events: compiled once, warned while running, then stopped on a hang.
    host.feed("pattern")->status(rt);
    host.feed("pattern")->status(rt);
    rt.request_warning(cp::kProgramDrawOverTime, "the programs of its panel took 19.0 ms a frame, above 16.7 ms");
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_done(6.0);
    host.feed("pattern")->status(rt);
    host.feed("pattern")->status(rt);
    REQUIRE(sink.events.size() == 3);
    CHECK(sink.events[1].fields["change"] == "compiled");
    CHECK(sink.events[2].fields["change"] == "warned");
    CHECK(sink.events[2].fields["code"] == cp::kProgramDrawOverTime);
    CHECK(sink.events[2].fields["pass"] == 0);
    const nlohmann::json jw = cd::draw_status_json(host.status().at("head_pattern"));
    CHECK(jw["state"] == "running");
    CHECK(jw["error"].is_null());
    CHECK(jw["warning"]["code"] == cp::kProgramDrawOverTime);
    REQUIRE(frame(h, rt).size() == 1);
    rt.frame_pending(cd::kHangGuardMs + 0.5);   // a workspace piece past the hang guard
    host.feed("pattern")->status(rt);
    REQUIRE(sink.events.size() == 4);
    CHECK(sink.events[3].fields["change"] == "stopped");
    CHECK(sink.events[3].fields["code"] == cp::kProgramDrawTimeout);
    CHECK(sink.events[3].panel == "pattern");
    const nlohmann::json j = cd::draw_status_json(host.status().at("head_pattern"));
    CHECK(j["state"] == "stopped");
    CHECK(j["error"]["code"] == cp::kProgramDrawTimeout);
    CHECK(j["warning"].is_null());
    CHECK(j["frame_limit_ms"] == 0.0);   // the piece states no draw.frame_ms

    // A program that leaves the blueprint leaves its panel; a changed piece gets a new revision.
    const std::uint64_t before = host.feed("pattern")->programs()[0].revision;
    blueprint.programs[0].bind["attn0"] = "live:other";
    host.reconcile(blueprint);
    CHECK(host.feed("pattern")->programs()[0].revision != before);
    blueprint.programs.erase(blueprint.programs.begin());
    host.reconcile(blueprint);
    CHECK(host.feed("pattern")->programs().empty());
    CHECK(host.status().count("head_pattern") == 0);
}

TEST_CASE("retained program inputs own the displayed resource versions") {
    cs::Blueprint blueprint;
    blueprint.programs = {instance_of("field", "attention_field", "panel")};
    cd::DrawHost host;
    host.set_resolver([](const cs::Blueprint&, const cs::Program&, cs::Piece* out) {
        *out = ex::attention_field();
        return cp::Verdict{};
    });
    host.reconcile(blueprint);
    auto values = ex::field_pattern();
    std::int64_t step = 1;
    host.set_resources([&](const std::string&, const std::string&, std::int64_t,
                          cd::ResourceVersion* out, std::uint64_t*) {
        *out = version("pattern", values, step);
        return true;
    });
    const auto retained = host.feed("panel")->snapshot();
    REQUIRE(retained != nullptr);
    step = 2;
    std::fill(values.begin(), values.end(), 0.0f);
    CHECK(caliper::source_gate(host.feed("panel")->sources()).step == 2);
    CHECK(caliper::source_gate(retained->sources()).step == 1);
    Host h;
    cd::DrawRuntime runtime(h.gfx, true, checks());
    const auto p = retained->programs().front();
    REQUIRE(runtime.install(p.piece, p.instance, p.pick_id).ok());
    cd::FrameInputs input;
    retained->frame(runtime, &input);
    CHECK(runtime.resource_step("pattern") == 1);
    const auto* snapshot = dynamic_cast<const cd::RetainedDrawFeed*>(retained.get());
    REQUIRE(snapshot != nullptr);
    const auto original = ex::field_pattern();
    REQUIRE(snapshot->captured.front().resources.front().bytes.size() == original.size() * sizeof(float));
    CHECK(std::memcmp(snapshot->captured.front().resources.front().bytes.data(), original.data(), original.size() * sizeof(float)) == 0);
    // The live feed must restore a replacement at the same step after a retained draw.
    step = 1;
    host.feed("panel")->frame(runtime, &input);
    retained->frame(runtime, &input);
    const auto retained_revision = runtime.resource_revision("pattern");
    host.feed("panel")->frame(runtime, &input);
    CHECK(runtime.resource_revision("pattern") > retained_revision);
    const auto live_revision = runtime.resource_revision("pattern");
    host.feed("panel")->frame(runtime, &input);
    CHECK(runtime.resource_revision("pattern") == live_revision);

    // Retained history must select its own bytes without another GPU upload in either direction.
    std::vector<cd::ResourceVersion> history;
    for (std::int64_t kept_step : {1, 2, 3}) {
        auto bytes = std::make_shared<std::vector<float>>(ex::field_pattern());
        std::fill(bytes->begin(), bytes->end(), static_cast<float>(kept_step));
        auto kept = version("pattern", *bytes, kept_step);
        kept.owner = bytes;
        kept.serial = kept_step;
        history.push_back(std::move(kept));
    }
    host.set_resources([&](const std::string&, const std::string&, std::int64_t cursor,
                          cd::ResourceVersion* out, std::uint64_t*) {
        *out = history.at(static_cast<std::size_t>(cursor - 1));
        return true;
    });
    host.set_resource_history([&](const std::string&, const std::string&) { return history; });
    host.set_cursor({1, 3, false, 1});
    host.feed("panel")->frame(runtime, &input);
    // A new live version must not hold a frame that selects an older resident step.
    auto next_bytes = std::make_shared<std::vector<float>>(ex::field_pattern());
    auto next = version("pattern", *next_bytes, 4);
    next.owner = next_bytes;
    next.serial = 4;
    history.push_back(next);
    const auto uploads = runtime.resource_uploads();
    const auto presentation_uploads = runtime.presentation_uploads();
    host.feed("panel")->frame(runtime, &input);
    CHECK(runtime.resource_uploads() > uploads);
    CHECK(runtime.presentation_uploads() == presentation_uploads);
    CHECK(runtime.resource_step("pattern") == 1);
    for (std::int64_t cursor : {1, 2, 3, 2, 1}) {
        h.gfx.clear_log();
        host.set_cursor({cursor, 3, false, static_cast<std::uint64_t>(cursor)});
        host.feed("panel")->frame(runtime, &input);
        CHECK(runtime.resource_step("pattern") == cursor);
        CHECK(h.gfx.count(gfx::RecordingBackend::OpKind::WriteBuffer) == 0);
        CHECK(h.gfx.count(gfx::RecordingBackend::OpKind::WriteTexture) == 0);
        const auto& expected = history.at(static_cast<std::size_t>(cursor - 1));
        const auto actual = h.gfx.buffer_bytes(runtime.internals().slots.front().buffer);
        REQUIRE(actual.size() >= expected.size);
        CHECK(std::memcmp(actual.data(), expected.bytes, expected.size) == 0);
        CHECK_FALSE(frame(h, runtime, input).empty());
    }
}
