// The requests of a live draw reach the renderer on the display thread, and each reply returns to the piece.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_render_owner.h"
#include "../../../../tests/support/interface_engine/panel_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

using caliper_ui::test::draw_live_until;
using caliper_ui::test::PanelSurface;
using caliper_ui::test::wrote;

TEST_CASE("ui_piece: live coordinate reads use the current viewport projection") {
    using namespace caliper_ui;
    PanelSurface surface;
    struct Projection final : UiPieceProjection {
        explicit Projection(float origin) : offset(origin) {}
        float offset;
        std::pair<float, float> world_to_pixels(double x, double y, double) const override {
            return {float(x) + offset, float(y)};
        }
        std::tuple<double, double, double> pixels_to_world(float x, float y, double z) const override {
            return {x - offset, y, z};
        }
    };
    struct Scene final : UiSceneProvider, UiPieceProjectionSource {
        bool owned = false;
        float offset = 0;
        BeginResult begin_viewport(std::string_view, std::string_view id, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            owned = id == "owned";
            offset = 10;
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override { offset = 20; }
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::unique_ptr<const UiPieceProjection> piece_projection() const override {
            if (!owned) return {};
            return std::make_unique<Projection>(offset);
        }
        std::pair<float, float> world_to_pixels(double, double, double) const override {
            CHECK_FALSE(owned);
            return {31, 2};
        }
        std::tuple<double, double, double> pixels_to_world(float, float, double z) const override {
            CHECK_FALSE(owned);
            return {1, 2, z};
        }
        UiSceneInput finish_viewport(ImDrawList*) override { return {}; }
        void abort_viewport() override {}
    } scene;
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_scene_provider(&scene);
    host.set_piece("projection", "projection", R"luau(
return { draw = function(_ctx: UiContext)
    if scene.begin("owned", 120, 60) then
        local x = scene.world_to_pixels(1, 2)
        scene.points("anchor", {xs = {1}, ys = {2}})
        local px, py = scene.world_to_pixels(1, 2)
        local wx, wy, wz = scene.pixels_to_world(px, py, 3)
        scene.finish()
        if x == 11 and px == 21 and wx == 1 and wy == 2 and wz == 3 then state.set("updated", true) end
    end
    if scene.begin("borrowed", 120, 60) then
        local x, y = scene.world_to_pixels(1, 2)
        local wx = scene.pixels_to_world(x, y, 3)
        scene.finish()
        if x == 31 and wx == 1 then state.set("direct", true) end
    end
end }
)luau");
    UiFrameInput input;
    const auto out = draw_live_until([&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto output = host.draw({12, 12}, {300, 250}, input, {});
        surface.end();
        REQUIRE_MESSAGE(output.error.ok(), output.error.message);
        return output;
    }, [](const auto& output) { return output.published; });
    CHECK(wrote(out, "updated"));
    CHECK(wrote(out, "direct"));
}

TEST_CASE("ui_piece: a quick live draw with scene requests publishes in its display frame") {
    using namespace caliper_ui;
    struct Scene final : UiSceneProvider {
        int requests = 0;
        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            ++requests;
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override { ++requests; }
        void stage_lines(std::string_view, const UiSceneLines&) override { ++requests; }
        std::pair<float, float> world_to_pixels(double x, double y, double) const override { return {float(x), float(y)}; }
        std::tuple<double, double, double> pixels_to_world(float x, float y, double z) const override { return {x, y, z}; }
        UiSceneInput finish_viewport(ImDrawList*) override {
            ++requests;
            return {};
        }
        void abort_viewport() override {}
    };
    const char* source = R"luau(
return { draw = function(_ctx: UiContext)
    if scene.begin("axes", 120, 60) then
        scene.lines("grid", {xs = {0, 1}, ys = {0, 1}})
        scene.points("digits", {xs = {1}, ys = {2}})
        scene.lines("trajectory", {xs = {0, 2}, ys = {0, 2}})
        scene.finish()
    end
    state.set("echo", state.get("turn"))
end }
)luau";
    // Each live draw posts five renderer requests.
    const auto run = [&](double quality_frame_ms, const auto& check) {
        PanelSurface surface;
        Scene scene;
        UiPanelHost host{UiPanelHost::Mode::Live};
        host.set_scene_provider(&scene);
        UiFrameLimits limits;
        limits.quality_frame_ms = quality_frame_ms;
        host.set_piece("axes", "axes", source, limits);
        UiFrameInput input;
        input.states = {{"turn", 0}};
        const auto draw = [&] {
            surface.begin({3, 3}, false);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 250}, input, {});
            surface.end();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        draw_live_until(draw, [](const auto& frame) { return frame.published; });
        check(scene, input, draw);
    };

    SUBCASE("the display serves all requests of a draw within the wait") {
        // The wait is long so that a sanitizer or a busy machine cannot hold the draw.
        run(10000, [](Scene& scene, UiFrameInput& input, const auto& draw) {
            for (int turn = 1; turn <= 4; ++turn) {
                input.states["turn"] = turn;
                const int before = scene.requests;
                const auto out = draw();
                REQUIRE(out.published);
                CHECK_FALSE(out.kept_last_good_frame);
                CHECK(scene.requests == before + 5);
                REQUIRE(wrote(out, "echo"));
                for (const auto& write : out.state_writes)
                    if (write.id == "echo") CHECK(write.value == turn);
            }
        });
    }
    SUBCASE("without a wait the display serves one request in each frame") {
        run(0, [](Scene& scene, UiFrameInput&, const auto& draw) {
            int draws = 0;
            const int before = scene.requests;
            draw_live_until([&] {
                const int served = scene.requests;
                auto out = draw();
                ++draws;
                CHECK(scene.requests <= served + 1);
                return out;
            }, [](const auto& frame) { return frame.published; });
            CHECK(scene.requests == before + 5);
            CHECK(draws >= 6);
        });
    }
}

TEST_CASE("ui_piece: a renderer exception retires the live frame and permits restart") {
    using namespace caliper_ui;
    PanelSurface surface;
    auto* const display = ImGui::GetCurrentContext();
    auto* const plot = ImPlot::GetCurrentContext();
    auto* const plot3d = ImPlot3D::GetCurrentContext();
    struct Scene final : UiSceneProvider {
        UiPanelHost* stop_on_exception = nullptr;
        const std::map<std::string, UiKeySpaceSnapshot>* borrowed_spaces = nullptr;
        bool open = false;
        int finishes = 0;
        int commits = 0;
        int rollbacks = 0;

        BeginResult begin_viewport(std::string_view, std::string_view, ImVec2, ImVec2,
                                   const UiSceneOpts&, const UiCanvasInput&, const UiLookColors&) override {
            open = true;
            return {true, {}};
        }
        void stage_points(std::string_view, const UiScenePoints&) override {}
        void stage_lines(std::string_view, const UiSceneLines&) override {}
        std::pair<float, float> world_to_pixels(double, double, double) const override { return {}; }
        std::tuple<double, double, double> pixels_to_world(float, float, double) const override { return {}; }
        UiSceneInput finish_viewport(ImDrawList*) override {
            if (++finishes == 1) {
                if (stop_on_exception)
                    stop_on_exception->stop();
                throw std::runtime_error("Fixture renderer failure");
            }
            open = false;
            return {};
        }
        void abort_viewport() override { open = false; }
        void set_key_spaces(const std::map<std::string, UiKeySpaceSnapshot>* spaces) override {
            borrowed_spaces = spaces;
        }
        void finish_key_mask_frame(bool commit) override {
            if (commit) ++commits;
            else ++rollbacks;
        }
    } scene;
    UiPanelHost host{UiPanelHost::Mode::Live};
    host.set_scene_provider(&scene);
    SUBCASE("a renderer failure reports its diagnostic") {}
    SUBCASE("Stop during the request takes priority over the renderer error") {
        scene.stop_on_exception = &host;
    }
    host.set_piece("renderer_failure", "renderer_failure", R"luau(
return { draw = function(_ctx: UiContext)
    state.set("attempt", true)
    if scene.begin("target", 120, 60) then
        scene.finish()
    end
    state.set("complete", true)
    ui.text("Render finished")
end }
)luau");

    UiFrameInput input;
    const auto draw = [&] {
        surface.begin({3, 3}, false);
        ++input.frame;
        auto out = host.draw({12, 12}, {300, 250}, input, {});
        REQUIRE(ImGui::GetCurrentContext() == display);
        REQUIRE(ImPlot::GetCurrentContext() == plot);
        REQUIRE(ImPlot3D::GetCurrentContext() == plot3d);
        CHECK(scene.borrowed_spaces == nullptr);
        surface.end();
        return out;
    };
    const auto next_result = [&] {
        auto out = draw();
        while (out.error.ok() && !out.published && !out.stopped) out = draw();
        return out;
    };

    const auto failed = next_result();
    if (scene.stop_on_exception) {
        CHECK(failed.stopped);
        CHECK(failed.error.ok());
    } else {
        CHECK(failed.error_card);
        CHECK(failed.error.code == caliper_codes::kProgramUiError);
        CHECK(failed.error.message.find("Fixture renderer failure") != std::string::npos);
    }
    CHECK_FALSE(host.busy());
    CHECK_FALSE(failed.published);
    CHECK(failed.state_writes.empty());
    CHECK(scene.finishes == 1);
    CHECK(scene.commits == 0);
    CHECK(scene.rollbacks == 1);
    CHECK_FALSE(scene.open);

    host.restart();
    const auto restarted = next_result();
    REQUIRE_MESSAGE(restarted.error.ok(), restarted.error.message);
    CHECK(restarted.published);
    CHECK(wrote(restarted, "complete"));
    CHECK(scene.finishes == 2);
    CHECK(scene.commits == 1);
    CHECK_FALSE(scene.open);
}
