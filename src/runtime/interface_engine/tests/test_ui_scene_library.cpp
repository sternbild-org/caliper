// The scene calls of a piece keep their scope and options, and an error closes the view of the provider.
#include "runtime/interface_engine/ui_scene_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_piece_check.h"
#include "runtime/interface_engine/ui_vm.h"
#include "runtime/ui/ui_recovery.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::RecordingBackend;

TEST_CASE("scene points and lines keep their source options separate") {
    using namespace caliper_ui;
    struct Scene : test::Backend {
        UiSceneSourcePoints points;
        UiSceneSourceLines lines;
        void scene_points_source(std::string_view, const UiSceneSourcePoints& value) override { points = value; }
        void scene_lines_source(std::string_view, const UiSceneSourceLines& value) override { lines = value; }
    } backend;

    UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if scene.begin("trace", 200, 160) then
        scene.points("samples", { source = "data", size_col = 3, vmin = -2 })
        scene.lines("path", { source = "data", strip = true, width = 3, vmin = -1 })
        scene.finish()
    end
end }
)luau"));
    const float values[] = {0, 1, 2, 1, 2, 4};
    UiFrameInput input;
    auto& source = input.raw_sources["data"];
    source.dtype = UiRawDType::f32;
    source.shape = {2, 3};
    source.data = reinterpret_cast<const std::uint8_t*>(values);
    source.byte_len = sizeof(values);
    REQUIRE(vm.frame(input, backend).ok());
    CHECK(backend.points.size_col.index_1based == 3);
    CHECK(backend.points.vmin == -2.0f);
    CHECK(backend.lines.vmin == -1.0f);
    CHECK(backend.lines.width == 3.0f);
    CHECK(backend.lines.strip);
}

TEST_CASE("ui_piece: scene.* ABI typechecking, scope rules, limits, fallback math, provider wiring, and error unwind") {
    SUBCASE("strict typechecking accepts full scene.* API and rejects type mismatches") {
        const std::string good_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local opts: SceneOpts = {
            camera = "pan_zoom",
            interactive = true,
            y_down = false,
            center_x = 0.0,
            center_y = 0.0,
            half_height = 2.0,
            lock_view = false,
            axes = false,
            labels = true,
            scale_bar = false,
        }
        if scene.begin("vp", 300, 200, opts) then
            local r: CanvasRect = scene.rect()
            local inp0: SceneInput = scene.input()
            local p: ScenePointsOpts = {
                xs = { 0.0, 1.0 },
                ys = { 0.0, 1.0 },
                zs = { 0.0, 0.5 },
                colors = { theme.accent, theme.warning },
                size = 6.0,
            }
            scene.points("pts", p)
            local l: SceneLinesOpts = {
                xs = { 0.0, 1.0 },
                ys = { 0.0, 1.0 },
                color = theme.line,
                width = 2.0,
                strip = true,
            }
            scene.lines("path", l)
            local px, py = scene.world_to_pixels(0.5, 0.5, 0.0)
            local wx, wy, wz = scene.pixels_to_world(px, py, 0.0)
            scene.draw_line(0, 0, px, py, theme.accent, 1.5)
            scene.draw_rect(px, py, math.min(10, r.w), math.min(10, r.h), theme.rule, 1.0)
            scene.draw_rect_filled(px, py, 4, 4, theme.plate)
            scene.draw_circle(px, py, 8, theme.warning, 1.0)
            scene.draw_circle_filled(px, py, 3, theme.status_run)
            scene.draw_text(px, py, string.format("%.1f %.1f %.1f", wx, wy, wz), theme.text, true)
            local inp1: SceneInput = scene.finish()
            if inp0.hovered and inp1.pick and inp1.pick.entity then
                state.set("picked", inp1.pick.entity)
            end
        end
    end,
}
)luau";
        const auto ok_res = caliper_ui::check_and_compile_ui_piece(good_src);
        CHECK_MESSAGE(ok_res.ok(), ok_res.diagnostic.code << ": " << ok_res.diagnostic.message);

        const std::string bad_type_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        scene.begin(123, 200, 200)
    end,
}
)luau";
        const auto bad_res = caliper_ui::check_and_compile_ui_piece(bad_type_src);
        CHECK_FALSE(bad_res.ok());
        CHECK(bad_res.diagnostic.code == caliper_codes::kPieceUiTypeError);
    }

    SUBCASE("scene.* outside scene.begin and invalid nesting fail cleanly") {
        const char* outside_calls[] = {
            "scene.points(\"p\", { xs = { 0 }, ys = { 0 } })",
            "scene.lines(\"l\", { xs = { 0, 1 }, ys = { 0, 1 } })",
            "local _r = scene.rect()",
            "local _i = scene.input()",
            "local _px, _py = scene.world_to_pixels(0, 0)",
            "local _wx, _wy, _wz = scene.pixels_to_world(0, 0)",
            "scene.draw_line(0, 0, 10, 10, theme.accent)",
            "scene.draw_rect(0, 0, 10, 10, theme.accent)",
            "scene.draw_rect_filled(0, 0, 10, 10, theme.accent)",
            "scene.draw_circle(5, 5, 4, theme.accent)",
            "scene.draw_circle_filled(5, 5, 4, theme.accent)",
            "scene.draw_text(5, 5, \"hi\", theme.text)",
            "local _i = scene.finish()",
        };
        for (const char* stmt : outside_calls) {
            CAPTURE(stmt);
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        " +
                std::string(stmt) + "\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            const auto res = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }

        const char* nesting_cases[] = {
            "if scene.begin(\"a\", 100, 100) then scene.begin(\"b\", 100, 100) end",
            "if plot.begin(\"p\") then scene.begin(\"a\", 100, 100) end",
            "if scene.begin(\"a\", 100, 100) then plot.begin(\"p\") end",
            "if scene.begin(\"a\", 100, 100) then canvas.begin(\"c\", 50, 50) end",
            "if scene.begin(\"a\", 100, 100) then canvas.reserve(\"c\", 50, 50) end",
            "local _i = canvas.begin(\"c\", 50, 50); scene.begin(\"a\", 100, 100)",
            "if scene.begin(\"a\", 100, 100) then ui.begin_table(\"t\", 2) end",
        };
        for (const char* stmt : nesting_cases) {
            CAPTURE(stmt);
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        " +
                std::string(stmt) + "\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            const auto res = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }

        // Legacy canvas.reserve followed by scene.begin cleanly closes the reserved canvas first.
        {
            const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _r, _i = canvas.reserve("c", 50, 50)
        canvas.rect_filled(0, 0, 10, 10, theme.accent)
        if scene.begin("s", 100, 100) then
            scene.draw_line(0, 0, 10, 10, theme.accent)
            scene.finish()
        end
    end,
}
)luau";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            const auto res = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        }
    }

    SUBCASE("enforces kSceneViewsMax, mismatched lengths, and non-finite inputs") {
        CHECK(caliper_ui::limits::kSceneViewsMax == 32);

        // Exceeding kSceneViewsMax = 32 fails with program.ui_over_limits.
        {
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
                "        for i = 1, " +
                std::to_string(caliper_ui::limits::kSceneViewsMax + 1) +
                " do\n            if scene.begin(\"v\" .. tostring(i), 80, 80) then\n"
                "                scene.finish()\n            end\n        end\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE(vm.load(src));
            RecordingBackend backend;
            const auto res = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiOverLimits);
        }

        // Points and lines in one frame succeed across frames.
        {
            const std::string exact_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local pxs: { number } = {}
        local pys: { number } = {}
        for i = 1, 10 do
            pxs[i] = i
            pys[i] = i
        end
        local lxs: { number } = {}
        local lys: { number } = {}
        for i = 1, 6 do
            lxs[i] = i
            lys[i] = -i
        end
        if scene.begin("v", 100, 100) then
            scene.points("pts", { xs = pxs, ys = pys })
            scene.lines("seg", { xs = lxs, ys = lys, strip = true })
            scene.finish()
        end
    end,
}
)luau";
            caliper_ui::UiVm vm;
            REQUIRE(vm.load(exact_src));
            RecordingBackend backend;
            const auto r1 = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_MESSAGE(r1.ok(), r1.error.code << ": " << r1.error.message);
            const auto r2 = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_MESSAGE(r2.ok(), r2.error.code << ": " << r2.error.message);
        }

        // Mismatched array lengths and NaN fail with program.ui_error.
        const char* bad_batches[] = {
            "scene.points(\"p\", { xs = { 0, 1 }, ys = { 0 } })",
            "scene.points(\"p\", { xs = { 0, 1 }, ys = { 0, 1 }, zs = { 0 } })",
            "scene.points(\"p\", { xs = { 0, 1 }, ys = { 0, 1 }, colors = { theme.accent } })",
            "scene.points(\"p\", { xs = { 0, 1 }, ys = { 0, 1 }, radii = { 1.0 } })",
            "scene.points(\"p\", { xs = { 0 / 0 }, ys = { 1.0 } })",
            "scene.lines(\"l\", { xs = { 0, 1 }, ys = { 0 } })",
            "scene.lines(\"l\", { xs = { 0, 1 }, ys = { 0, 1 / 0 } })",
        };
        for (const char* stmt : bad_batches) {
            CAPTURE(stmt);
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n"
                "        if scene.begin(\"v\", 100, 100) then\n            " +
                std::string(stmt) +
                "\n            scene.finish()\n        end\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            RecordingBackend backend;
            const auto res = vm.frame(caliper_ui::UiFrameInput{}, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }

    SUBCASE("CPU fallback ortho round-trip, mock UiSceneProvider, frozen PickData, and error unwind") {
        PieceDisplay ui;
        ImGuiErrorCounter errors;
        const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

        // 1. CPU-only fallback: verify +y UP (y_down=false) and +y DOWN (y_down=true) viewport-local round-trips
        //    with non-zero viewport origin below header widgets.
        {
            const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.text("Header above viewport")
        ui.button("Top Action", 100, 24)
        if scene.begin("up", 200, 100, { center_x = 1.0, center_y = -0.5, half_height = 2.0, y_down = false }) then
            local r = scene.rect()
            local cx, cy = scene.world_to_pixels(1.0, -0.5)
            local tx, ty = scene.world_to_pixels(1.0, 1.5)
            local wx, wy, wz = scene.pixels_to_world(tx, ty, 3.25)
            scene.draw_circle_filled(cx, cy, 4.0, theme.accent)
            local inp = scene.finish()
            if not table.isfrozen(r) or not table.isfrozen(inp) then
                error("scene rect and input must be frozen")
            end
            state.set("up_check", { cx - (r.w * 0.5), cy - (r.h * 0.5), ty, wx, wy, wz, r.x, r.y })
        end
        if scene.begin("down", 200, 100, { center_x = 0.0, center_y = 0.0, half_height = 1.0, y_down = true }) then
            local r = scene.rect()
            local bx, by = scene.world_to_pixels(0.0, 1.0)
            local wx, wy, _ = scene.pixels_to_world(bx, by)
            scene.finish()
            state.set("down_check", { by - r.h, wx, wy })
        end
    end,
}
)luau";
            caliper_ui::UiPanelHost host;
            host.set_piece("prog_scene_cpu", "sha256:scene_cpu", src);
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(500.0f, 400.0f));
            ImGui::Begin("Scene CPU Host");
            caliper_ui::UiFrameInput in;
            in.panel_id = "ui_cpu";
            in.frame = 1;
            const auto out = host.draw(ImVec2(10.0f, 10.0f), ImVec2(480.0f, 380.0f), in, look);
            ImGui::End();
            ui.end_frame();

            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
            CHECK(out.scene_views_drawn == 2);
            CHECK(out.canvas_primitives_drawn == 1);
            REQUIRE(out.state_writes.size() == 2);
            const auto& up = out.state_writes[0].value;
            CHECK(up[0].get<double>() == doctest::Approx(0.0).epsilon(1e-3));
            CHECK(up[1].get<double>() == doctest::Approx(0.0).epsilon(1e-3));
            CHECK(up[2].get<double>() == doctest::Approx(0.0).epsilon(1e-3));
            CHECK(up[3].get<double>() == doctest::Approx(1.0).epsilon(1e-3));
            CHECK(up[4].get<double>() == doctest::Approx(1.5).epsilon(1e-3));
            CHECK(up[5].get<double>() == doctest::Approx(3.25).epsilon(1e-3));
            CHECK(up[6].get<double>() >= 10.0);
            CHECK(up[7].get<double>() > 40.0);
            const auto& dn = out.state_writes[1].value;
            CHECK(dn[0].get<double>() == doctest::Approx(0.0).epsilon(1e-3));
            CHECK(dn[1].get<double>() == doctest::Approx(0.0).epsilon(1e-3));
            CHECK(dn[2].get<double>() == doctest::Approx(1.0).epsilon(1e-3));
            CHECK_MESSAGE(errors.count == 0, errors.first_message);
        }

        // 2. Mock UiSceneProvider + frozen PickData + mid-scene error unwind.
        struct MockSceneProvider final : caliper_ui::UiSceneProvider {
            int begins = 0;
            int points_calls = 0;
            int lines_calls = 0;
            int finishes = 0;
            int aborts = 0;
            std::string last_panel;
            std::string last_viewport;
            std::size_t last_points_n = 0;
            std::size_t last_lines_n = 0;
            caliper_ui::UiSceneInput next_input;

            BeginResult begin_viewport(
                std::string_view panel_id,
                std::string_view viewport_id,
                ImVec2 /*rmin*/,
                ImVec2 /*rmax*/,
                const caliper_ui::UiSceneOpts& /*opts*/,
                const caliper_ui::UiCanvasInput& canvas_input,
                const caliper_ui::UiLookColors& /*look*/) override {
                ++begins;
                last_panel = std::string(panel_id);
                last_viewport = std::string(viewport_id);
                next_input.canvas = canvas_input;
                return {true, next_input};
            }
            void stage_points(std::string_view /*part_id*/, const caliper_ui::UiScenePoints& pts) override {
                ++points_calls;
                last_points_n = pts.count;
            }
            void stage_lines(std::string_view /*part_id*/, const caliper_ui::UiSceneLines& lines) override {
                ++lines_calls;
                last_lines_n = lines.count;
            }
            std::pair<float, float> world_to_pixels(double x, double y, double /*z*/) const override {
                return {static_cast<float>(x * 10.0 + 50.0), static_cast<float>(y * 10.0 + 60.0)};
            }
            std::tuple<double, double, double> pixels_to_world(float px, float py, double z) const override {
                return {(static_cast<double>(px) - 50.0) / 10.0, (static_cast<double>(py) - 60.0) / 10.0, z};
            }
            caliper_ui::UiSceneInput finish_viewport(ImDrawList* dl) override {
                ++finishes;
                if (dl)
                    dl->AddRectFilled(ImVec2(10.0f, 10.0f), ImVec2(20.0f, 20.0f), 0xff223344u);
                return next_input;
            }
            void abort_viewport() override { ++aborts; }
        };

        {
            MockSceneProvider provider;
            caliper_ui::UiPickData pk;
            pk.entity = "samples";
            pk.index = 7;
            pk.x = 0.25;
            pk.y = -0.75;
            pk.fields["score"] = 0.95;
            provider.next_input.pick = pk;

            const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if scene.begin("vp_main", 220, 160) then
            scene.points("samples", { xs = { 0, 1, 2 }, ys = { 0, 1, 0 }, size = 5 })
            scene.lines("edges", { xs = { 0, 1 }, ys = { 0, 1 }, strip = true, width = 2 })
            local px, py = scene.world_to_pixels(2, 3)
            scene.draw_circle_filled(px, py, 3, theme.accent)
            local inp = scene.finish()
            if not inp.pick or not table.isfrozen(inp.pick) then
                error("expected frozen pick")
            end
            if not inp.pick.fields or not table.isfrozen(inp.pick.fields) then
                error("expected frozen pick.fields")
            end
            state.set("pick_entity", inp.pick.entity or "")
            state.set("pick_idx", inp.pick.index or -1)
            state.set("pick_score", inp.pick.fields["score"] or -1)
        end
    end,
}
)luau";
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("prog_scene_mock", "sha256:scene_mock", src);
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(500.0f, 400.0f));
            ImGui::Begin("Scene Mock Host");
            caliper_ui::UiFrameInput in;
            in.panel_id = "ui_mock";
            in.frame = 1;
            const auto out = host.draw(ImVec2(10.0f, 10.0f), ImVec2(480.0f, 380.0f), in, look);
            ImGui::End();
            ui.end_frame();

            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
            CHECK(provider.begins == 1);
            CHECK(provider.points_calls == 1);
            CHECK(provider.lines_calls == 1);
            CHECK(provider.finishes == 1);
            CHECK(provider.aborts == 0);
            CHECK(provider.last_panel == "ui_mock");
            CHECK(provider.last_viewport == "vp_main");
            CHECK(provider.last_points_n == 3);
            CHECK(provider.last_lines_n == 2);
            REQUIRE(out.state_writes.size() == 3);
            CHECK(out.state_writes[0].value.get<std::string>() == "samples");
            CHECK(out.state_writes[1].value.get<double>() == 7.0);
            CHECK(out.state_writes[2].value.get<double>() == doctest::Approx(0.95));
            CHECK_MESSAGE(errors.count == 0, errors.first_message);
        }

        // 3. Mid-scene runtime error unwinds ImDrawListSplitter, clip rect, and provider cleanly.
        {
            MockSceneProvider provider;
            const std::string err_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if scene.begin("vp_err", 200, 150) then
            scene.draw_line(10, 10, 50, 50, theme.accent, 2.0)
            error("boom mid-scene")
        end
    end,
}
)luau";
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("prog_scene_err", "sha256:scene_err", err_src);
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(500.0f, 400.0f));
            ImGui::Begin("Scene Err Host");
            caliper_ui::UiFrameInput in;
            in.panel_id = "ui_err";
            in.frame = 1;
            const auto out = host.draw(ImVec2(10.0f, 10.0f), ImVec2(480.0f, 380.0f), in, look);
            ImGui::End();
            ui.end_frame();

            CHECK_FALSE(out.error.ok());
            CHECK(out.error.code == caliper_codes::kProgramUiError);
            CHECK(out.error_card);
            CHECK(provider.begins == 1);
            CHECK(provider.finishes == 0);
            CHECK(provider.aborts == 1);
            CHECK_FALSE(caliper_host::UiCheckpoint::in_scene());
            CHECK_MESSAGE(errors.count == 0, errors.first_message);
        }

        // 4. ui.begin_table inside scene.begin raises a clean Luau error and unwinds splitter/provider cleanly.
        {
            MockSceneProvider provider;
            const std::string tbl_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if scene.begin("vp_tbl", 200, 150) then
            if ui.begin_table("bad_tbl", 2) then
                ui.end_table()
            end
            scene.finish()
        end
    end,
}
)luau";
            caliper_ui::UiPanelHost host;
            host.set_scene_provider(&provider);
            host.set_piece("prog_scene_tbl", "sha256:scene_tbl", tbl_src);
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(500.0f, 400.0f));
            ImGui::Begin("Scene Table Guard Host");
            caliper_ui::UiFrameInput in;
            in.panel_id = "ui_tbl_err";
            in.frame = 1;
            const auto out = host.draw(ImVec2(10.0f, 10.0f), ImVec2(480.0f, 380.0f), in, look);
            ImGui::End();
            ui.end_frame();

            CHECK_FALSE(out.error.ok());
            CHECK(out.error.code == caliper_codes::kProgramUiError);
            CHECK(out.error.message.find("begin_table") != std::string::npos);
            CHECK(out.error_card);
            CHECK(provider.begins == 1);
            CHECK(provider.finishes == 0);
            CHECK(provider.aborts == 1);
            CHECK_FALSE(caliper_host::UiCheckpoint::in_scene());
            CHECK_MESSAGE(errors.count == 0, errors.first_message);
        }
    }
}
