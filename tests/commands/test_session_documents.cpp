// Tests of AppSession document notifications and staged blueprint publication.
#include "app/builder/panel_renderer.h"
#include "compute/programs/pieces.h"
#include "core/blueprint/blueprint.h"
#include "core/blueprint/format.h"
#include "core/commands/command.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/resolve.h"
#include "core/session/session.h"
#include "support/app_fixture.h"
#include "support/app_session_fixture.h"
#include "support/test_wait.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cb = caliper_builder;
using nlohmann::json;
using caliper_test::TempDir;
using caliper_test::inv;
using caliper_test::FrameLoop;
using caliper_test::b64;
using caliper_test::call;
using caliper_test::options;

// The app shows the blueprint page for every instrument.open that succeeds, from any
// origin, and for a new or opened blueprint of an agent (the origins agent and
// mcp), since the person reviews an agent's edits on that page and would
// otherwise not see the blueprint the side chat's agent builds from the live page.
// The person's own blueprint.new (F3, a drop) shows the page by its own path, in
// build mode, and a program with the person's token (api) leaves the page alone.
TEST_CASE("app session: the blueprint page shows for every instrument.open and for an agent's new or opened blueprint") {
    TempDir t("blueprints-opened");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    // The command counts the page before its answer comes, so the count is final after call().
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Mine"}})).ok);   // ui
    CHECK(loop.session.blueprints_opened() == 0);
    REQUIRE(call(s, inv("instrument.save")).ok);
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Theirs"}}, cb::CommandOrigin::agent)).ok);
    CHECK(loop.session.blueprints_opened() == 1);
    REQUIRE(call(s, inv("instrument.save")).ok);
    REQUIRE(call(s, inv("blueprint.open", {{"path", "instruments/mine/mine.blueprint.toml"}}, cb::CommandOrigin::mcp)).ok);
    CHECK(loop.session.blueprints_opened() == 2);
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Program"}}, cb::CommandOrigin::api)).ok);
    CHECK(loop.session.blueprints_opened() == 2);
    CHECK_FALSE(call(s, inv("blueprint.new", {{"id", "Bad Id"}}, cb::CommandOrigin::agent)).ok);
    CHECK(loop.session.blueprints_opened() == 2);
    REQUIRE(call(s, inv("instrument.save")).ok);
    REQUIRE(call(s, inv("instrument.open", {{"id", "theirs"}})).ok);   // ui
    CHECK(loop.session.blueprints_opened() == 3);
}

TEST_CASE("app session: staged blueprint stays offscreen until blueprint.check passes cleanly") {
    TempDir t("staged-gate");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    // Tiny valid 2x3 PNG base64 for the fake seam.
    const std::string tiny_png_b64 = b64(std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\x0d", 4) +
                                         "IHDR" + std::string("\0\0\0\x02", 4) + std::string("\0\0\0\x03", 4) +
                                         std::string(17, '\0'));

    class FakeCheckSeam final : public caliper_host::PanelRenderSeam {
    public:
        std::atomic<bool> fail_render{true};
        std::string png_b64;
        explicit FakeCheckSeam(std::string png) : png_b64(std::move(png)) {}
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData&, int width,
                                       int height) override {
            return cb::CommandOutput::ok({{"png_base64", png_b64}, {"width", width}, {"height", height}});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& bp, const std::vector<cb::PanelData>&,
                                          int width, int height) override {
            json panels = json::array();
            json runtime_errors = json::array();
            for (const auto& p : bp.panels) {
                const std::string err = fail_render.load() ? "ui.runtime_error: boom" : "";
                if (!err.empty()) runtime_errors.push_back(p.id + ": " + err);
                panels.push_back({
                    {"id", p.id},
                    {"primitive", cb::blueprint::to_string(p.primitive)},
                    {"width", width},
                    {"height", height},
                    {"png_base64", png_b64},
                    {"frame_ms", 1.2},
                    {"runtime_error", err},
                    {"missing_sources", json::array()},
                    {"empty_sources", json::array()},
                    {"nan_sources", json::array()},
                    {"clipped_text", json::array()},
                    {"overlapping_text", json::array()},
                });
            }
            return cb::CommandOutput::ok({
                {"total_frame_ms", 1.2 * static_cast<double>(bp.panels.size())},
                {"panels", std::move(panels)},
                {"runtime_errors", std::move(runtime_errors)},
                {"missing_sources", json::array()},
                {"empty_sources", json::array()},
                {"nan_values", json::array()},
                {"clipped_text", json::array()},
                {"overlapping_text", json::array()},
                {"lint", json::array()},
            });
        }
    };

    auto seam = std::make_shared<FakeCheckSeam>(tiny_png_b64);
    loop.session.set_panel_renderer(seam);

    // 1. Agent stages a new blueprint: blueprints_opened stays 0 and displayed_open_blueprint is empty.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Staged Draft"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    CHECK(s.open_blueprint_staged());
    CHECK_FALSE(s.displayed_open_blueprint().has_value());
    CHECK(loop.session.blueprints_opened() == 0);
    CHECK(loop.session.agent_blueprints_opened() == 0);

    // 2. Adding a state, a panel, and an interactive UI piece edits the staged draft without revealing it.
    REQUIRE(call(s, inv("state.create", {{"id", "v"}, {"type", "number"}, {"default", 0.0}}, cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "stage"}, {"primitive", "ui"}, {"title", "Stage"}},
                        cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("program.create",
                        {{"id", "stage_ui"},
                         {"panel", "stage"},
                         {"piece", {{"name", "staged_demo"}, {"version", 1}, {"from", "inline"}}},
                         {"inline",
                          {{"name", "staged_demo"},
                           {"version", 1},
                           {"ui", {{"frame_ms", 8.0}}},
                           {"files",
                            {{"ui",
                              "--!strict\nreturn {\n  draw = function(_ctx: UiContext): ()\n"
                              "    local cur = state.get(\"v\")\n"
                              "    local _ = canvas.begin(\"c\", 240, 140)\n"
                              "    local lp = canvas.local_pointer()\n"
                              "    if lp.active then state.set(\"v\", lp.x) end\n"
                              "    canvas.rect_filled(8, 8, 40, 40, theme.accent)\n"
                              "    canvas.text(12, 64, tostring(cur), theme.text, { size = 14 })\n"
                              "    canvas.finish()\n"
                              "  end,\n}\n"}}}}}},
                        cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());
    CHECK_FALSE(s.displayed_open_blueprint().has_value());
    CHECK(loop.session.blueprints_opened() == 0);

    // 3. Failing blueprint.check leaves blueprint staged and blueprints_opened == 0.
    const cb::CommandResult bad_check = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(bad_check.ok);
    CHECK(bad_check.result()["ok"] == false);
    CHECK(bad_check.result()["staged"] == true);
    CHECK(bad_check.result()["revealed"] == false);
    CHECK(s.open_blueprint_staged());
    CHECK_FALSE(s.displayed_open_blueprint().has_value());
    CHECK(loop.session.blueprints_opened() == 0);

    // 4. Passing blueprint.check promotes the staged blueprint and increments blueprints_opened to 1.
    seam->fail_render.store(false);
    const cb::CommandResult good_check = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(good_check.ok);
    INFO("good_check=", good_check.result().dump());
    CHECK(good_check.result()["ok"] == true);
    CHECK(good_check.result()["staged"] == false);
    CHECK(good_check.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Staged Draft");
    CHECK(loop.session.blueprints_opened() == 1);
    CHECK(loop.session.agent_blueprints_opened() == 1);

    // 5. Staged blueprint.set_text holds replacement offscreen while displayed_open_blueprint keeps the verified one.
    std::string updated_text = s.open_blueprint()->text;
    const auto pos = updated_text.find("Staged Draft");
    REQUIRE(pos != std::string::npos);
    updated_text.replace(pos, std::string("Staged Draft").size(), "Verified V2");
    seam->fail_render.store(true);
    REQUIRE(call(s, inv("blueprint.set_text", {{"text", updated_text}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    CHECK(s.open_blueprint_staged());
    CHECK(s.open_blueprint()->blueprint.instrument.title == "Verified V2");
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Staged Draft");
    CHECK(loop.session.blueprints_opened() == 1);

    seam->fail_render.store(false);
    const cb::CommandResult reveal_v2 = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(reveal_v2.ok);
    CHECK(reveal_v2.result()["ok"] == true);
    CHECK(reveal_v2.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Verified V2");
    CHECK(loop.session.blueprints_opened() == 2);

    // 6. Staged blueprint.new preserves the previously displayed blueprint until blueprint.check reveals the new one.
    seam->fail_render.store(true);
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Staged V3"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    CHECK(s.open_blueprint_staged());
    CHECK(s.open_blueprint()->blueprint.instrument.title == "Staged V3");
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Verified V2");
    CHECK(loop.session.blueprints_opened() == 2);

    REQUIRE(call(s, inv("state.create", {{"id", "v"}, {"type", "number"}, {"default", 0.0}}, cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "stage3"}, {"primitive", "ui"}, {"title", "Stage 3"}},
                        cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("program.create",
                        {{"id", "stage3_ui"},
                         {"panel", "stage3"},
                         {"piece", {{"name", "staged_demo_v3"}, {"version", 1}, {"from", "inline"}}},
                         {"inline",
                          {{"name", "staged_demo_v3"},
                           {"version", 1},
                           {"ui", {{"frame_ms", 8.0}}},
                           {"files",
                            {{"ui",
                              "--!strict\nreturn {\n  draw = function(_ctx: UiContext): ()\n"
                              "    local cur = state.get(\"v\")\n"
                              "    local _ = canvas.begin(\"c\", 240, 140)\n"
                              "    local lp = canvas.local_pointer()\n"
                              "    if lp.active then state.set(\"v\", lp.x) end\n"
                              "    canvas.rect_filled(8, 8, 40, 40, theme.accent)\n"
                              "    canvas.text(12, 64, tostring(cur), theme.text, { size = 14 })\n"
                              "    canvas.finish()\n"
                              "  end,\n}\n"}}}}}},
                        cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Verified V2");
    CHECK(loop.session.blueprints_opened() == 2);

    seam->fail_render.store(false);
    const cb::CommandResult reveal_v3 = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(reveal_v3.ok);
    CHECK(reveal_v3.result()["ok"] == true);
    CHECK(reveal_v3.result()["staged"] == false);
    CHECK(reveal_v3.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Staged V3");
    CHECK(loop.session.blueprints_opened() == 3);
}

TEST_CASE("app session: undo and redo after blueprint.check reveal keep displayed blueprint live") {
    TempDir t("staged-undo-redo");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    const std::string tiny_png_b64 = b64(std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\x0d", 4) +
                                         "IHDR" + std::string("\0\0\0\x02", 4) + std::string("\0\0\0\x03", 4) +
                                         std::string(17, '\0'));

    class PassCheckSeam final : public caliper_host::PanelRenderSeam {
    public:
        std::string png_b64;
        explicit PassCheckSeam(std::string png) : png_b64(std::move(png)) {}
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData&, int width,
                                       int height) override {
            return cb::CommandOutput::ok({{"png_base64", png_b64}, {"width", width}, {"height", height}});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& bp, const std::vector<cb::PanelData>&,
                                          int width, int height) override {
            json panels = json::array();
            for (const auto& p : bp.panels) {
                panels.push_back({
                    {"id", p.id},
                    {"primitive", cb::blueprint::to_string(p.primitive)},
                    {"width", width},
                    {"height", height},
                    {"png_base64", png_b64},
                    {"frame_ms", 1.0},
                    {"runtime_error", ""},
                    {"missing_sources", json::array()},
                    {"empty_sources", json::array()},
                    {"nan_sources", json::array()},
                    {"clipped_text", json::array()},
                    {"overlapping_text", json::array()},
                });
            }
            return cb::CommandOutput::ok({
                {"total_frame_ms", static_cast<double>(bp.panels.size())},
                {"panels", std::move(panels)},
                {"runtime_errors", json::array()},
                {"missing_sources", json::array()},
                {"empty_sources", json::array()},
                {"nan_values", json::array()},
                {"clipped_text", json::array()},
                {"overlapping_text", json::array()},
                {"lint", json::array()},
            });
        }
    };
    loop.session.set_panel_renderer(std::make_shared<PassCheckSeam>(tiny_png_b64));

    REQUIRE(call(s, inv("blueprint.new", {{"title", "Undo Live"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("state.create", {{"id", "v"}, {"type", "number"}, {"default", 0.0}}, cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "stage"}, {"primitive", "ui"}, {"title", "Stage"}},
                        cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("program.create",
                        {{"id", "stage_ui"},
                         {"panel", "stage"},
                         {"piece", {{"name", "undo_demo"}, {"version", 1}, {"from", "inline"}}},
                         {"inline",
                          {{"name", "undo_demo"},
                           {"version", 1},
                           {"ui", {{"frame_ms", 8.0}}},
                           {"files",
                            {{"ui",
                              "--!strict\nreturn {\n  draw = function(_ctx: UiContext): ()\n"
                              "    local cur = state.get(\"v\")\n"
                              "    local _ = canvas.begin(\"c\", 240, 140)\n"
                              "    local lp = canvas.local_pointer()\n"
                              "    if lp.active then state.set(\"v\", lp.x) end\n"
                              "    canvas.rect_filled(8, 8, 40, 40, theme.accent)\n"
                              "    canvas.text(12, 64, tostring(cur), theme.text, { size = 14 })\n"
                              "    canvas.finish()\n"
                              "  end,\n}\n"}}}}}},
                        cb::CommandOrigin::agent))
                .ok);
    const cb::CommandResult revealed = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(revealed.ok);
    REQUIRE(revealed.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.programs.size() == 1);

    // Undo of an edit originally recorded while staged must not re-stage or wipe displayed_open_blueprint().
    REQUIRE(call(s, inv("history.undo")).ok);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.programs.empty());
    CHECK(s.displayed_open_blueprint()->blueprint == s.open_blueprint()->blueprint);

    // Redo must also keep the document revealed and update displayed_open_blueprint().
    REQUIRE(call(s, inv("history.redo")).ok);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.programs.size() == 1);
    CHECK(s.displayed_open_blueprint()->blueprint == s.open_blueprint()->blueprint);

    // Staged blueprint.set_text -> reveal -> undo/redo also stays revealed and tracks live edits.
    std::string v2_text = s.open_blueprint()->text;
    const auto pos = v2_text.find("Undo Live");
    REQUIRE(pos != std::string::npos);
    v2_text.replace(pos, std::string("Undo Live").size(), "Undo Live V2");
    REQUIRE(call(s, inv("blueprint.set_text", {{"text", v2_text}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    const cb::CommandResult revealed_v2 = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(revealed_v2.ok);
    REQUIRE(revealed_v2.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Undo Live V2");

    REQUIRE(call(s, inv("history.undo")).ok);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Undo Live");

    REQUIRE(call(s, inv("history.redo")).ok);
    CHECK_FALSE(s.open_blueprint_staged());
    REQUIRE(s.displayed_open_blueprint().has_value());
    CHECK(s.displayed_open_blueprint()->blueprint.instrument.title == "Undo Live V2");
}

TEST_CASE("app session: displayed panel resolution stays on displayed blueprint during staged set_text") {
    TempDir t("staged-resolve-displayed");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    const std::string tiny_png_b64 = b64(std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\x0d", 4) +
                                         "IHDR" + std::string("\0\0\0\x02", 4) + std::string("\0\0\0\x03", 4) +
                                         std::string(17, '\0'));

    class PassSeam final : public caliper_host::PanelRenderSeam {
    public:
        std::string png_b64;
        explicit PassSeam(std::string png) : png_b64(std::move(png)) {}
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData&, int width,
                                       int height) override {
            return cb::CommandOutput::ok({{"png_base64", png_b64}, {"width", width}, {"height", height}});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& bp, const std::vector<cb::PanelData>&,
                                          int width, int height) override {
            json panels = json::array();
            for (const auto& p : bp.panels) {
                panels.push_back({
                    {"id", p.id},
                    {"primitive", cb::blueprint::to_string(p.primitive)},
                    {"width", width},
                    {"height", height},
                    {"png_base64", png_b64},
                    {"frame_ms", 1.0},
                    {"runtime_error", ""},
                    {"missing_sources", json::array()},
                    {"empty_sources", json::array()},
                    {"nan_sources", json::array()},
                    {"clipped_text", json::array()},
                    {"overlapping_text", json::array()},
                });
            }
            return cb::CommandOutput::ok({
                {"total_frame_ms", static_cast<double>(bp.panels.size())},
                {"panels", std::move(panels)},
                {"runtime_errors", json::array()},
                {"missing_sources", json::array()},
                {"empty_sources", json::array()},
                {"nan_values", json::array()},
                {"clipped_text", json::array()},
                {"overlapping_text", json::array()},
                {"lint", json::array()},
            });
        }
    };
    loop.session.set_panel_renderer(std::make_shared<PassSeam>(tiny_png_b64));

    REQUIRE(call(s, inv("blueprint.new", {{"title", "Displayed V1"}})).ok);
    REQUIRE(call(s, inv("state.create", {{"id", "v"}, {"type", "number"}, {"default", 0.0}})).ok);
    REQUIRE(call(s, inv("source.add", {{"id", "s1"}, {"sql", "SELECT 10 AS x"}})).ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "tbl"}, {"primitive", "table"}, {"bind", {{"rows", "s1"}}}})).ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "ctrl"}, {"primitive", "ui"}, {"title", "Control"}})).ok);
    REQUIRE(call(s, inv("program.create",
                        {{"id", "ctrl_ui"},
                         {"panel", "ctrl"},
                         {"piece", {{"name", "disp_ctrl"}, {"version", 1}, {"from", "inline"}}},
                         {"inline",
                          {{"name", "disp_ctrl"},
                           {"version", 1},
                           {"ui", {{"frame_ms", 8.0}}},
                           {"files",
                            {{"ui",
                              "--!strict\nreturn {\n  draw = function(_ctx: UiContext): ()\n"
                              "    local cur = state.get(\"v\")\n"
                              "    local _ = canvas.begin(\"c\", 240, 140)\n"
                              "    local lp = canvas.local_pointer()\n"
                              "    if lp.active then state.set(\"v\", lp.x) end\n"
                              "    canvas.rect_filled(8, 8, 40, 40, theme.accent)\n"
                              "    canvas.text(12, 64, tostring(cur), theme.text, { size = 14 })\n"
                              "    canvas.finish()\n"
                              "  end,\n}\n"}}}}}}))
                .ok);

    const cb::PanelData v1_disp = s.resolve_displayed("tbl");
    REQUIRE_MESSAGE(v1_disp.error.ok(), v1_disp.error.message);
    REQUIRE(v1_disp.slots.size() == 1);
    CHECK(v1_disp.slots[0].values == json{{10}});

    std::string v2_text = s.open_blueprint()->text;
    const auto pos = v2_text.find("SELECT 10 AS x");
    REQUIRE(pos != std::string::npos);
    v2_text.replace(pos, std::string("SELECT 10 AS x").size(), "SELECT 99 AS x");
    REQUIRE(call(s, inv("blueprint.set_text", {{"text", v2_text}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    CHECK(s.open_blueprint_staged());

    // Live displayed resolution stays on displayed_blueprint (V1), while resolve() and panel.data inspect the staged draft (V2).
    const cb::PanelData during_disp = s.resolve_displayed("tbl");
    REQUIRE_MESSAGE(during_disp.error.ok(), during_disp.error.message);
    REQUIRE(during_disp.slots.size() == 1);
    CHECK(during_disp.slots[0].values == json{{10}});

    const cb::PanelData during_draft = s.resolve("tbl");
    REQUIRE_MESSAGE(during_draft.error.ok(), during_draft.error.message);
    REQUIRE(during_draft.slots.size() == 1);
    CHECK(during_draft.slots[0].values == json{{99}});

    const cb::CommandResult pd_res = call(s, inv("panel.data", {{"panel", "tbl"}}, cb::CommandOrigin::agent));
    REQUIRE_MESSAGE(pd_res.ok, pd_res.error.message);
    CHECK(pd_res.result()["data"]["rows"] == json{{99}});

    // Once revealed, resolve_displayed switches to V2.
    const cb::CommandResult checked = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(checked.ok);
    CHECK(checked.result()["revealed"] == true);
    CHECK_FALSE(s.open_blueprint_staged());
    const cb::PanelData after_disp = s.resolve_displayed("tbl");
    REQUIRE_MESSAGE(after_disp.error.ok(), after_disp.error.message);
    REQUIRE(after_disp.slots.size() == 1);
    CHECK(after_disp.slots[0].values == json{{99}});
}

TEST_CASE("app session: non-boolean staged argument on blueprint.new fails cleanly without throwing") {
    TempDir t("bad-staged-type");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    const cb::CommandResult bad_str =
        call(s, inv("blueprint.new", {{"title", "Bad Staged"}, {"staged", "bad"}}, cb::CommandOrigin::agent));
    CHECK_FALSE(bad_str.ok);
    CHECK(bad_str.error.code == "command.invalid_args");
    CHECK(loop.session.blueprints_opened() == 0);

    const cb::CommandResult bad_num =
        call(s, inv("blueprint.new", {{"title", "Bad Staged Num"}, {"staged", 5}}, cb::CommandOrigin::agent));
    CHECK_FALSE(bad_num.ok);
    CHECK(bad_num.error.code == "command.invalid_args");
    CHECK(loop.session.blueprints_opened() == 0);

    REQUIRE(call(s, inv("blueprint.new", {{"title", "Recovered"}}, cb::CommandOrigin::agent)).ok);
    CHECK(loop.session.blueprints_opened() == 1);
}

TEST_CASE("app session: blueprint.check with reveal=false keeps blueprint staged until reveal=true") {
    TempDir t("staged-reveal-flag");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    const std::string tiny_png_b64 = b64(std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\x0d", 4) +
                                         "IHDR" + std::string("\0\0\0\x02", 4) + std::string("\0\0\0\x03", 4) +
                                         std::string(17, '\0'));

    class PassSeam final : public caliper_host::PanelRenderSeam {
    public:
        std::string png_b64;
        explicit PassSeam(std::string png) : png_b64(std::move(png)) {}
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData&, int width,
                                       int height) override {
            return cb::CommandOutput::ok({{"png_base64", png_b64}, {"width", width}, {"height", height}});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& bp, const std::vector<cb::PanelData>&,
                                          int width, int height) override {
            json panels = json::array();
            for (const auto& p : bp.panels) {
                panels.push_back({
                    {"id", p.id},
                    {"primitive", cb::blueprint::to_string(p.primitive)},
                    {"width", width},
                    {"height", height},
                    {"png_base64", png_b64},
                    {"frame_ms", 1.0},
                    {"runtime_error", ""},
                    {"missing_sources", json::array()},
                    {"empty_sources", json::array()},
                    {"nan_sources", json::array()},
                    {"clipped_text", json::array()},
                    {"overlapping_text", json::array()},
                });
            }
            return cb::CommandOutput::ok({
                {"total_frame_ms", static_cast<double>(bp.panels.size())},
                {"panels", std::move(panels)},
                {"runtime_errors", json::array()},
                {"missing_sources", json::array()},
                {"empty_sources", json::array()},
                {"nan_values", json::array()},
                {"clipped_text", json::array()},
                {"overlapping_text", json::array()},
                {"lint", json::array()},
            });
        }
    };

    loop.session.set_panel_renderer(std::make_shared<PassSeam>(tiny_png_b64));

    REQUIRE(call(s, inv("blueprint.new", {{"title", "Reveal Flag"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("state.create", {{"id", "v"}, {"type", "number"}, {"default", 0.0}}, cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("panel.create", {{"id", "stage"}, {"primitive", "ui"}, {"title", "Original"}},
                        cb::CommandOrigin::agent))
                .ok);
    REQUIRE(call(s, inv("program.create",
                        {{"id", "stage_ui"},
                         {"panel", "stage"},
                         {"piece", {{"name", "reveal_flag_demo"}, {"version", 1}, {"from", "inline"}}},
                         {"inline",
                          {{"name", "reveal_flag_demo"},
                           {"version", 1},
                           {"ui", {{"frame_ms", 8.0}}},
                           {"files",
                            {{"ui",
                              "--!strict\nreturn {\n  draw = function(_ctx: UiContext): ()\n"
                              "    local cur = state.get(\"v\")\n"
                              "    local _ = canvas.begin(\"c\", 240, 140)\n"
                              "    local lp = canvas.local_pointer()\n"
                              "    if lp.active then state.set(\"v\", lp.x) end\n"
                              "    canvas.rect_filled(8, 8, 40, 40, theme.accent)\n"
                              "    canvas.text(12, 64, tostring(cur), theme.text, { size = 14 })\n"
                              "    canvas.finish()\n"
                              "  end,\n}\n"}}}}}},
                        cb::CommandOrigin::agent))
                .ok);

    // Check with reveal=false passes without revealing.
    const cb::CommandResult dry_check =
        call(s, inv("blueprint.check", {{"reveal", false}}, cb::CommandOrigin::agent));
    REQUIRE(dry_check.ok);
    CHECK(dry_check.result()["ok"] == true);
    CHECK(dry_check.result()["revealed"] == false);
    CHECK(dry_check.result()["staged"] == true);
    CHECK(s.open_blueprint_staged());
    CHECK_FALSE(s.displayed_open_blueprint().has_value());
    CHECK(loop.session.blueprints_opened() == 0);

    // Edit title, then check with reveal=true promotes the verified draft.
    REQUIRE(call(s, inv("panel.patch", {{"id", "stage"}, {"patch", {{"title", "Updated"}}}}, cb::CommandOrigin::agent))
                .ok);
    const cb::CommandResult reveal_check = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(reveal_check.ok);
    CHECK(reveal_check.result()["ok"] == true);
    CHECK(reveal_check.result()["revealed"] == true);
    CHECK(reveal_check.result()["staged"] == false);
    CHECK_FALSE(s.open_blueprint_staged());
    const auto displayed = s.displayed_open_blueprint();
    REQUIRE(displayed.has_value());
    const cb::blueprint::Panel* shown = displayed->blueprint.find_panel("stage");
    REQUIRE(shown != nullptr);
    CHECK(shown->title == "Updated");
    CHECK(loop.session.blueprints_opened() == 1);
}

TEST_CASE("app session: blueprint.check reveals staged blueprint on design warnings and blocks on correctness errors") {
    TempDir t("staged-design-warnings");
    FrameLoop loop;
    loop.run(options(t.str("ws")));
    cb::Session& s = loop.open();
    caliper_test::on_drain(s, [&] { s.set_review(cb::CommandOrigin::agent, false); });

    const std::string tiny_png_b64 = b64(std::string("\x89PNG\r\n\x1a\n", 8) + std::string("\0\0\0\x0d", 4) +
                                         "IHDR" + std::string("\0\0\0\x02", 4) + std::string("\0\0\0\x03", 4) +
                                         std::string(17, '\0'));

    class LintSeam final : public caliper_host::PanelRenderSeam {
    public:
        std::atomic<bool> emit_blank_error{false};
        std::atomic<bool> emit_runtime_error{false};
        std::atomic<bool> emit_loading{false};
        std::atomic<bool> emit_partial_frame{false};
        std::atomic<double> panel_frame_ms{1.0};
        std::string png_b64;
        explicit LintSeam(std::string png) : png_b64(std::move(png)) {}
        cb::CommandOutput render_panel(const cb::blueprint::Blueprint&, const cb::PanelData&, int width,
                                       int height) override {
            return cb::CommandOutput::ok({{"png_base64", png_b64}, {"width", width}, {"height", height}});
        }
        cb::CommandOutput check_blueprint(const cb::blueprint::Blueprint& bp, const std::vector<cb::PanelData>&,
                                          int width, int height) override {
            json panels = json::array();
            json lint = json::array();
            json runtime_errors = json::array();
            const double fms = panel_frame_ms.load();
            for (const auto& p : bp.panels) {
                const std::string error = emit_runtime_error.load() ? "program.ui_error: Draw failed." : "";
                if (!error.empty()) runtime_errors.push_back(p.id + ": " + error);
                panels.push_back({
                    {"id", p.id},
                    {"primitive", cb::blueprint::to_string(p.primitive)},
                    {"width", width},
                    {"height", height},
                    {"png_base64", png_b64},
                    {"frame_ms", fms},
                    {"loading", emit_loading.load()},
                    {"partial_frame", emit_partial_frame.load()},
                    {"runtime_error", error},
                    {"missing_sources", json::array()},
                    {"empty_sources", json::array()},
                    {"nan_sources", json::array()},
                    {"clipped_text", json::array()},
                    {"overlapping_text", json::array()},
                });
                if (emit_blank_error.load()) {
                    lint.push_back({
                        {"severity", "error"},
                        {"code", "blueprint.lint_empty_render"},
                        {"message", "Panel '" + p.id + "' rendered a blank content area."},
                        {"where", "panel." + p.id},
                        {"line", 0},
                        {"column", 0},
                    });
                }
            }
            return cb::CommandOutput::ok({
                {"total_frame_ms", fms * static_cast<double>(bp.panels.size())},
                {"panels", std::move(panels)},
                {"runtime_errors", std::move(runtime_errors)},
                {"missing_sources", json::array()},
                {"empty_sources", json::array()},
                {"nan_values", json::array()},
                {"clipped_text", json::array()},
                {"overlapping_text", json::array()},
                {"lint", std::move(lint)},
            });
        }
    };

    auto seam = std::make_shared<LintSeam>(tiny_png_b64);
    loop.session.set_panel_renderer(seam);

    // 1. Staged blueprint with no slider or transport emits blueprint.lint_no_continuous_link as a warning,
    //    passes blueprint.check, and reveals the staged blueprint.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Confusion Pair"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS x, 2 AS y"}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s,
                 inv("panel.create",
                     {{"id", "pair"}, {"primitive", "series"}, {"bind", {{"x", "one.x"}, {"y", {"one.y"}}}}},
                     cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());

    // When both a warning and a correctness lint are present, blueprint.check fails and returns both.
    seam->emit_blank_error.store(true);
    const cb::CommandResult both = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(both.ok);
    CHECK(both.result()["ok"] == false);
    CHECK(both.result()["staged"] == true);
    CHECK(both.result()["revealed"] == false);
    REQUIRE(both.result()["lint"].size() == 2);
    CHECK(both.result()["lint"][0]["code"] == "blueprint.lint_no_continuous_link");
    CHECK(both.result()["lint"][0]["severity"] == "warning");
    CHECK(both.result()["lint"][1]["code"] == "blueprint.lint_empty_render");
    CHECK(both.result()["lint"][1]["severity"] == "error");

    // When only the continuous-link warning remains, blueprint.check passes and reveals the blueprint.
    seam->emit_blank_error.store(false);
    const cb::CommandResult warn_only = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(warn_only.ok);
    CHECK(warn_only.result()["ok"] == true);
    CHECK(warn_only.result()["staged"] == false);
    CHECK(warn_only.result()["revealed"] == true);
    REQUIRE(warn_only.result()["lint"].size() == 1);
    CHECK(warn_only.result()["lint"][0]["code"] == "blueprint.lint_no_continuous_link");
    CHECK(warn_only.result()["lint"][0]["severity"] == "warning");
    CHECK(warn_only.result()["lint"][0]["message"].get<std::string>().find(
              "add a slider or the step transport and link it to a view") != std::string::npos);
    CHECK(loop.session.blueprints_opened() == 1);

    // The session fallback reports small host timing overruns with their full precision.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Slow Warning"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS x, 2 AS y"}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s,
                 inv("panel.create",
                     {{"id", "pair"}, {"primitive", "series"}, {"bind", {{"x", "one.x"}, {"y", {"one.y"}}}}},
                     cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());
    seam->panel_frame_ms.store(16.004);
    const cb::CommandResult slow_only = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(slow_only.ok);
    CHECK(slow_only.result()["ok"] == true);
    CHECK(slow_only.result()["staged"] == false);
    CHECK(slow_only.result()["revealed"] == true);
    bool saw_slow_warning = false;
    for (const auto& item : slow_only.result()["lint"]) {
        if (item["code"] == "piece.ui_lint_slow_frame") {
            saw_slow_warning = true;
            CHECK(item["severity"] == "warning");
            const std::string msg = item["message"].get<std::string>();
            CHECK(msg.find("16.004 ms") != std::string::npos);
            CHECK(msg.find("16.0 ms") != std::string::npos);
            CHECK(msg.find("host-reported") != std::string::npos);
            CHECK(msg.find("draw less in a frame or move the work into a program") != std::string::npos);
        }
    }
    CHECK(saw_slow_warning);

    // A runtime error from the host blocks reveal. A long host time alone reports a warning.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Host Timing"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS x, 2 AS y"}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s,
                 inv("panel.create",
                     {{"id", "pair"}, {"primitive", "series"}, {"bind", {{"x", "one.x"}, {"y", {"one.y"}}}}},
                     cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());
    seam->panel_frame_ms.store(120.0);
    seam->emit_runtime_error.store(true);
    const cb::CommandResult host_error = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(host_error.ok);
    CHECK(host_error.result()["ok"] == false);
    CHECK(host_error.result()["staged"] == true);
    CHECK(host_error.result()["revealed"] == false);
    CHECK(s.open_blueprint_staged());
    CHECK(host_error.result()["runtime_errors"] == json::array({"pair: program.ui_error: Draw failed."}));
    REQUIRE(host_error.result()["panels"].size() == 1);
    CHECK(host_error.result()["panels"][0]["runtime_error"] == "program.ui_error: Draw failed.");
    CHECK(host_error.result()["lint"].dump().find("piece.ui_lint_slow_frame") == std::string::npos);

    seam->emit_runtime_error.store(false);
    const cb::CommandResult long_draw = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(long_draw.ok);
    CHECK(long_draw.result()["ok"] == true);
    CHECK(long_draw.result()["staged"] == false);
    CHECK(long_draw.result()["revealed"] == true);
    CHECK(long_draw.result()["runtime_errors"].empty());
    bool saw_long_draw = false;
    for (const auto& item : long_draw.result()["lint"]) {
        if (item["code"] != "piece.ui_lint_slow_frame") continue;
        saw_long_draw = true;
        CHECK(item["severity"] == "warning");
        const std::string message = item["message"].get<std::string>();
        CHECK(message.find("host-reported") != std::string::npos);
        CHECK(message.find("120.0 ms") != std::string::npos);
    }
    CHECK(saw_long_draw);

    // Incomplete (loading or partial_frame) panels block reveal and skip the session slow-frame warning fallback.
    REQUIRE(call(s, inv("blueprint.new", {{"title", "Incomplete Frame"}, {"staged", true}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s, inv("source.add", {{"id", "one"}, {"sql", "SELECT 1 AS x, 2 AS y"}}, cb::CommandOrigin::agent)).ok);
    REQUIRE(call(s,
                 inv("panel.create",
                     {{"id", "pair"}, {"primitive", "series"}, {"bind", {{"x", "one.x"}, {"y", {"one.y"}}}}},
                     cb::CommandOrigin::agent))
                .ok);
    CHECK(s.open_blueprint_staged());
    seam->panel_frame_ms.store(120.0);
    seam->emit_loading.store(true);
    const cb::CommandResult loading_draw = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(loading_draw.ok);
    CHECK(loading_draw.result()["ok"] == false);
    CHECK(loading_draw.result()["staged"] == true);
    CHECK(loading_draw.result()["revealed"] == false);
    CHECK(s.open_blueprint_staged());
    CHECK(loading_draw.result()["lint"].dump().find("piece.ui_lint_slow_frame") == std::string::npos);

    seam->emit_loading.store(false);
    seam->emit_partial_frame.store(true);
    const cb::CommandResult partial_draw = call(s, inv("blueprint.check", json::object(), cb::CommandOrigin::agent));
    REQUIRE(partial_draw.ok);
    CHECK(partial_draw.result()["ok"] == false);
    CHECK(partial_draw.result()["staged"] == true);
    CHECK(partial_draw.result()["revealed"] == false);
    CHECK(s.open_blueprint_staged());
    CHECK(partial_draw.result()["lint"].dump().find("piece.ui_lint_slow_frame") == std::string::npos);

    seam->emit_loading.store(false);
    seam->emit_partial_frame.store(false);

    // A declared UI quality budget of 0.0014 ms retains its value in the session fallback.
    {
        cb::blueprint::Piece piece;
        piece.name = "subtenth_fallback";
        piece.version = 1;
        piece.ui = cb::blueprint::Ui{0.0014};
        piece.files["ui.luau"] =
            "return { draw = function(_ctx: UiContext) "
            "canvas.begin('c', 120, 80) "
            "local nx, _ny, d = canvas.drag('h', 20, 20) "
            "if d.changed then state.set('v', nx) end "
            "canvas.rect_filled(4, 4, 40, 20, theme.accent) "
            "canvas.finish() end }\n";
        piece.hash = cb::programs::piece_hash(piece);

        cb::blueprint::Blueprint bp;
        bp.version = cb::blueprint::kFormatVersion;
        bp.instrument.title = "Subtenth Fallback";
        cb::blueprint::StateVar sv;
        sv.id = "v";
        sv.type = cb::blueprint::StateType::number;
        sv.default_value = 0.0;
        bp.states.push_back(sv);
        cb::blueprint::Panel panel;
        panel.id = "main";
        panel.primitive = cb::blueprint::Primitive::ui;
        panel.title = "Main";
        bp.panels.push_back(panel);
        bp.pieces.push_back(piece);
        cb::blueprint::Program prog;
        prog.id = "main_ui";
        prog.panel = "main";
        prog.piece = cb::blueprint::PieceRef{piece.name, piece.version, piece.hash,
                                             cb::blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(prog);

        seam->panel_frame_ms.store(0.25);
        const cb::CommandResult sub = call(
            s, inv("blueprint.check", {{"text", cb::blueprint::to_toml(bp)}}, cb::CommandOrigin::agent));
        REQUIRE(sub.ok);
        CHECK(sub.result()["ok"] == true);
        bool saw_sub = false;
        for (const auto& item : sub.result()["lint"]) {
            if (item["code"] == "piece.ui_lint_slow_frame") {
                saw_sub = true;
                CHECK(item["severity"] == "warning");
                const std::string msg = item["message"].get<std::string>();
                CHECK(msg.find("0.25 ms") != std::string::npos);
                CHECK(msg.find("exceeding its 0.0014 ms") != std::string::npos);
            }
        }
        CHECK(saw_sub);
    }
}
