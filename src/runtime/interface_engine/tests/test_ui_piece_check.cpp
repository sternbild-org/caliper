// The strict checker accepts a valid script and reports the position of a wrong argument, option or method.
#include "runtime/interface_engine/ui_piece_check.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

using caliper_ui::test::RecordingBackend;

TEST_CASE("ui_piece: static type-check refuses type errors with exact 1-based line and column") {
    SUBCASE("passing string to ui.slider numeric argument") {
        const std::string src =
            "--!strict\n"
            "return {\n"
            "    draw = function(ctx: UiContext): ()\n"
            "        local _v, _c = ui.slider(\"Gain\", \"bad\", 0, 1)\n"
            "    end,\n"
            "}\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(res.diagnostic.line == 4);
        CHECK(res.diagnostic.column == 42);
        CHECK_FALSE(res.diagnostic.message.empty());
    }

    SUBCASE("calling unknown method ui.nonexistent()") {
        const std::string src =
            "return {\n"
            "    draw = function(ctx: UiContext): ()\n"
            "        ui.nonexistent()\n"
            "    end,\n"
            "}\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(res.diagnostic.line == 3);
        CHECK(res.diagnostic.column == 9);
        CHECK_FALSE(res.diagnostic.message.empty());
    }
}

TEST_CASE("ui_piece: a piece loads only with the scene option values that a draw accepts") {
    // The option stands on line 4.
    const auto script = [](const std::string& option) {
        return "local declared: string = \"orbit\"\n"
               "return { draw = function(_ctx: UiContext): ()\n"
               "    if scene.begin(\"view\", 64, 64, {\n"
               "        " + option + ",\n"
               "    }) then\n"
               "        scene.finish()\n"
               "    end\n"
               "end }\n";
    };
    for (const char* option : {"up = \"y\"", "up = \"z\"", "camera = \"pan_zoom\"", "camera = \"orbit\""}) {
        CAPTURE(option);
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(script(option)), vm.diagnostic().message);
        caliper_ui::test::Backend backend;
        CHECK(vm.frame({}, backend).ok());
    }
    // A wrong value, an empty text and a variable that the script declares as a string.
    for (const std::string value : {"\"+z\"", "\"none\"", "\"\"", "declared"}) {
        for (const std::string key : {"up", "camera"}) {
            const std::string option = key + " = " + value;
            CAPTURE(option);
            caliper_ui::UiVm vm;
            CHECK_FALSE(vm.load(script(option)));
            const caliper_ui::UiDiagnostic& refused = vm.diagnostic();
            CHECK(refused.code == caliper_codes::kPieceUiTypeError);
            CHECK(refused.line == 4);
            for (const char* accepted : {key == "up" ? "\"y\"" : "\"pan_zoom\"", key == "up" ? "\"z\"" : "\"orbit\""})
                CHECK_MESSAGE(refused.message.find(accepted) != std::string::npos, refused.message);
        }
    }
}

TEST_CASE("ui_piece: parse, directive, type function, require, and sandbox global isolation") {
    SUBCASE("syntax error") {
        const std::string src =
            "return {\n"
            "    draw = function(ctx: UiContext): ()\n"
            "        local x = (\n"
            "    end,\n"
            "}\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiParseError);
        CHECK(res.diagnostic.line >= 3);
    }

    SUBCASE("--!nocheck rejected") {
        const std::string src =
            "--!nocheck\n"
            "return { draw = function(ctx) end }\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiParseError);
        CHECK(res.diagnostic.line == 1);
    }

    SUBCASE("--!nonstrict rejected") {
        const std::string src =
            "--!nonstrict\n"
            "return { draw = function(ctx: UiContext): () end }\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiParseError);
        CHECK(res.diagnostic.line == 1);
    }

    SUBCASE("type function rejected") {
        const std::string src =
            "type function Evil(t)\n"
            "    return t\n"
            "end\n"
            "return { draw = function(ctx: UiContext): () end }\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiParseError);
        CHECK(res.diagnostic.line == 1);
    }

    SUBCASE("require rejected") {
        const std::string src =
            "local m = require(\"foo\")\n"
            "return { draw = function(ctx: UiContext): () local _ = m end }\n";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_FALSE(res.ok());
        const bool expected =
            res.diagnostic.code == caliper_codes::kPieceUiTypeError ||
            res.diagnostic.code == caliper_codes::kPieceUiParseError;
        CHECK(expected);
    }

    SUBCASE("source exceeding 64 KiB rejected") {
        std::string big(caliper_ui::limits::kSourceBytesMax + 1, ' ');
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(big);
        CHECK_FALSE(res.ok());
        CHECK(res.diagnostic.code == caliper_codes::kPieceUiParseError);
    }

    SUBCASE("forbidden globals absent at runtime and safe libs frozen") {
        const std::string src = R"luau(
return {
    draw = function(ctx: UiContext): ()
        local g: any = _G
        local forbidden = {
            "io", "os", "debug", "coroutine", "print",
            "getfenv", "setfenv", "loadstring", "gcinfo", "newproxy", "require"
        }
        for _, name in ipairs(forbidden) do
            if g[name] ~= nil then
                error("forbidden global present: " .. name)
            end
        end
        if not table.isfrozen(math) then
            error("math library is not frozen")
        end
        if not table.isfrozen(ui) then
            error("ui table is not frozen")
        end
        ui.text("sandbox ok")
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(backend.calls.size() == 1);
        CHECK(backend.calls[0].label == "sandbox ok");
    }
}

TEST_CASE("ui_piece: strict type checking of canvas input, plot interaction/heatmap, and image APIs") {
    SUBCASE("all new signatures pass strict type checking including 1- and 2-return canvas.reserve") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local r1 = canvas.reserve("c1", 100, 50)
        canvas.rect(r1.x, r1.y, r1.w, r1.h, theme.rule)

        local r2, inp = canvas.reserve("c2", 120, 60)
        local inp2 = canvas.input()
        local _h: boolean = inp.hovered and inp2.active
        local _mx: number = inp.x + inp.y + inp.dx + inp.dy + inp.drag_x + inp.drag_y + inp.wheel + inp.wheel_x
        local _primary: boolean = inp.down or inp.clicked or inp.double_clicked or inp.released
        if inp.clicked or inp.double_clicked or inp.down or inp.released then
            _primary = true
        end
        local _btn: boolean = inp.buttons_down.left or inp.buttons_clicked.right or inp.buttons_double_clicked.middle or inp.buttons_released.left
        local _mod: boolean = inp.mods.ctrl or inp.mods.shift or inp.mods.alt or inp.mods.super
        local _unused = { _h, _mx, _primary, _btn, _mod }

        local arr_vals: { number } = { 0.0, 0.5, 1.0, 0.25 }
        canvas.image(r2.x, r2.y, 40, 40, arr_vals, 2, 2, { colormap = "viridis", min = 0.0, max = 1.0, border = true })

        local t = sources.tensor("img")
        if t ~= nil then
            canvas.image(r2.x, r2.y, 40, 40, t, { colormap = "greys", border = false })
            local img_inp: ImageInput = ui.image("img_tensor", t, { width = 64, height = 64, colormap = "magma" })
            local _tx: number? = img_inp.tex_x
            local _ty: number? = img_inp.tex_y
            local _ib: boolean = img_inp.clicked or img_inp.double_clicked or img_inp.down or img_inp.released
            local _im: boolean = img_inp.buttons_clicked.left or img_inp.buttons_double_clicked.right or img_inp.buttons_down.middle or img_inp.buttons_released.left
            local _ = { _tx, _ty, _ib, _im }
        end

        local img_inp2: ImageInput = ui.image("img_arr", arr_vals, 2, 2, { width = 32, height = 32 })
        local _ih: boolean = img_inp2.hovered and img_inp2.clicked
        local _ = _ih

        if plot.begin("Interact", { height = 200, x_min = 0, x_max = 10, y_min = 0, y_max = 10 }) then
            plot.heatmap("h_arr", arr_vals, 2, 2, {
                colormap = "viridis",
                scale_min = 0.0,
                scale_max = 1.0,
                label_format = "%.1f",
                x_min = 0.0,
                x_max = 2.0,
                y_min = 0.0,
                y_max = 2.0,
                col_major = false,
            })
            if t ~= nil then
                plot.heatmap("h_ten", t, { colormap = "rdbu" })
            end

            local _c0, _cx0, _cy0 = plot.clicked()
            local _c1, _cx1, _cy1 = plot.clicked("right")
            local _c2, _cx2, _cy2 = plot.clicked(2)
            local _dc, _dcx, _dcy = plot.double_clicked("left")

            local _lx, _lxc = plot.drag_line_x("line_x", 2.0, { color = theme.accent, thickness = 2.0, no_fit = true })
            local _ly, _lyc = plot.drag_line_y(7, 3.0, { no_inputs = false, delayed = false })
            local _px, _py, _pc = plot.drag_point("pt", 4.0, 5.0, { size = 5.0 })
            local _rx1, _ry1, _rx2, _ry2, _rc = plot.drag_rect("rc", 1.0, 1.0, 3.0, 3.0)

            local sx, sy = plot.plot_to_pixels(5.0, 5.0)
            local _ox, _oy = plot.pixels_to_plot(sx, sy)
            local lim: PlotLimits = plot.limits()
            local _span = (lim.x_max - lim.x_min) + (lim.y_max - lim.y_min)

            plot.draw_line(sx, sy, sx + 10, sy + 10, theme.accent, 1.5)
            plot.draw_rect(sx, sy, 20, -15, theme.rule, 1.0)
            plot.draw_rect_filled(sx, sy, -10, 10, theme.plate)
            plot.draw_circle(sx, sy, 8, theme.warning, 1.0)
            plot.draw_circle_filled(sx, sy, 4, theme.status_run)
            plot.draw_text(sx, sy, "pt", theme.text, true)

            local _keep = { _c0, _cx0, _cy0, _c1, _cx1, _cy1, _c2, _cx2, _cy2, _dc, _dcx, _dcy,
                            _lx, _lxc, _ly, _lyc, _px, _py, _pc, _rx1, _ry1, _rx2, _ry2, _rc, _ox, _oy, _span }
            plot.finish()
        end
    end,
}
)luau";
        const caliper_ui::UiCheckResult checked = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_MESSAGE(checked.ok(), checked.diagnostic.code << ": " << checked.diagnostic.message);
        CHECK_FALSE(checked.bytecode.empty());
    }

    SUBCASE("invalid argument types are rejected by strict checker") {
        const std::string bad_drag_id = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if plot.begin("P") then
            local _x, _c = plot.drag_line_x(true, 1.0)
            plot.finish()
        end
    end,
}
)luau";
        const caliper_ui::UiCheckResult res1 = caliper_ui::check_and_compile_ui_piece(bad_drag_id);
        CHECK_FALSE(res1.ok());
        CHECK(res1.diagnostic.code == caliper_codes::kPieceUiTypeError);

        const std::string bad_p2p = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _x, _y = plot.plot_to_pixels("bad", 1.0)
    end,
}
)luau";
        const caliper_ui::UiCheckResult res2 = caliper_ui::check_and_compile_ui_piece(bad_p2p);
        CHECK_FALSE(res2.ok());
        CHECK(res2.diagnostic.code == caliper_codes::kPieceUiTypeError);
    }

    SUBCASE("indexing primary mouse-button booleans like inp.clicked.left is rejected by strict checker") {
        const char* const bad_canvas_fields[] = {
            "inp.clicked.left",
            "inp.double_clicked.left",
            "inp.down.left",
            "inp.released.left",
        };
        for (const char* expr : bad_canvas_fields) {
            CAPTURE(expr);
            const std::string src =
                "--!strict\n"
                "return {\n"
                "    draw = function(_ctx: UiContext): ()\n"
                "        local _r, inp = canvas.reserve(\"c\", 80, 40)\n"
                "        if " + std::string(expr) + " then\n"
                "            ui.text(\"clicked\")\n"
                "        end\n"
                "    end,\n"
                "}\n";
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
            CHECK_FALSE(res.ok());
            CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        }

        const char* const bad_image_fields[] = {
            "img_inp.clicked.left",
            "img_inp.double_clicked.left",
            "img_inp.down.left",
            "img_inp.released.left",
        };
        for (const char* expr : bad_image_fields) {
            CAPTURE(expr);
            const std::string src =
                "--!strict\n"
                "return {\n"
                "    draw = function(_ctx: UiContext): ()\n"
                "        local img_inp = ui.image(\"img\", { 0.0, 1.0, 1.0, 0.0 }, 2, 2)\n"
                "        if " + std::string(expr) + " then\n"
                "            ui.text(\"clicked\")\n"
                "        end\n"
                "    end,\n"
                "}\n";
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
            CHECK_FALSE(res.ok());
            CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        }
    }
}

TEST_CASE("ui_piece: 2-D vector canvas strict Luau type declarations and option checks") {
    SUBCASE("all new canvas.* functions, option tables, CanvasInput extensions, and CanvasLocalPointer pass --!strict") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local w0, h0 = canvas.text_size("pre-measure")
        local w1, h1 = canvas.text_size("mono", true)
        local text_opts: CanvasTextOpts = { mono = true, size = 16, align_x = 0.5, align_y = 0.5, id = "lbl" }
        local w2, h2 = canvas.text_size("opts", text_opts)
        local _sum: number = w0 + h0 + w1 + h1 + w2 + h2

        local inp: CanvasInput = canvas.begin("vec_strict", 320, 200)
        local _ox: number = inp.origin_x
        local _oy: number = inp.origin_y
        local _pr: boolean = inp.pressed
        local _dr: boolean = inp.dragging
        local _bp: boolean = inp.buttons_pressed.left or inp.buttons_pressed.right or inp.buttons_pressed.middle
        local _ht: string? = inp.hit
        local _ = _ox + _oy + (if _pr or _dr or _bp or _ht ~= nil then 1 else 0)

        local lp: CanvasLocalPointer = canvas.local_pointer()
        local _lp_ok: boolean = lp.hovered or lp.active or lp.down or lp.pressed or lp.dragging or lp.released or lp.clicked or lp.double_clicked
        local _lp_n: number = lp.x + lp.y + lp.dx + lp.dy + lp.origin_x + lp.origin_y + lp.drag_x + lp.drag_y
        local _2 = _lp_n + (if _lp_ok then 1 else 0)

        canvas.push_transform()
        canvas.translate(10, 20)
        canvas.rotate(0.25)
        canvas.scale(1.5)
        canvas.scale(1.2, 0.8)
        local sx, sy = canvas.to_screen(5, 6)
        local lx, ly = canvas.to_local(sx, sy)
        local _3 = lx + ly
        canvas.reset_transform()
        canvas.pop_transform()

        local fopts: FillOpts = { rule = "evenodd", id = "path_fill", hit_padding = 2.0 }
        local sopts: StrokeOpts = {
            join = "round",
            cap = "square",
            miter_limit = 6.0,
            screen_space = true,
            id = "path_stroke",
            hit_padding = 1.5,
        }

        canvas.begin_path()
        canvas.move_to(10, 10)
        canvas.line_to(90, 10)
        canvas.quad_to(110, 40, 90, 80)
        canvas.cubic_to(60, 100, 30, 60, 10, 80)
        canvas.arc(50, 50, 12, 0, 3.14159)
        canvas.arc(50, 50, 12, 0, 3.14159, true)
        canvas.close_path()
        canvas.fill(theme.accent, fopts)
        canvas.stroke(theme.line, 2.5, sopts)

        canvas.polygon({ { 0, 0 }, { 40, 0 }, { 20, 30 } }, theme.plate, { rule = "nonzero", id = "poly" })
        canvas.polygon({ 0, 0, 40, 0, 20, 30 }, theme.plate)
        canvas.polyline({ { 0, 0 }, { 20, 20 } }, theme.line, false, 2.0, { join = "bevel", cap = "butt" })
        canvas.polyline({ 0, 0, 20, 20 }, theme.line, true, 1.5, sopts)
        canvas.line(0, 0, 50, 50, theme.accent, 2.0, sopts)
        canvas.bezier_cubic(0, 0, 10, 20, 30, 20, 40, 0, theme.warning, 2.0, sopts)
        canvas.bezier_quad(0, 0, 20, 30, 40, 0, theme.status_run, 2.0, sopts)
        canvas.rect(4, 4, 40, 20, theme.rule, 1.0, sopts)
        canvas.rect_filled(4, 4, 40, 20, theme.deep, fopts)
        canvas.rounded_rect(10, 10, 60, 30, 6, theme.rule, 1.5, sopts)
        canvas.rounded_rect_filled(10, 10, 60, 30, 6, theme.plate, fopts)
        canvas.circle(50, 50, 15, theme.accent, 2.0, sopts)
        canvas.circle_filled(50, 50, 15, theme.accent, fopts)
        canvas.ellipse(80, 60, 24, 12, theme.line, 1.5, sopts)
        canvas.ellipse_filled(80, 60, 24, 12, theme.plate, fopts)
        canvas.text(10, 10, "legacy bool", theme.text, true)
        canvas.text(20, 30, "styled", theme.text, text_opts)
        canvas.image(0, 0, 16, 16, { 0, 1, 1, 0 }, 2, 2, { colormap = "viridis" })

        local mid_hit: string? = canvas.hit()
        local end_hit: string? = canvas.finish()
        local _4 = if mid_hit ~= nil or end_hit ~= nil then 1 else 0
    end,
}
)luau";
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        CHECK_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
    }

    SUBCASE("mismatched field types in FillOpts, StrokeOpts, and CanvasTextOpts fail strict type check") {
        const char* bad_sources[] = {
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 100, 100)\n"
            "    canvas.rect_filled(0, 0, 10, 10, theme.accent, { rule = 123 })\n"
            "    canvas.finish()\nend }\n",
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 100, 100)\n"
            "    canvas.line(0, 0, 10, 10, theme.accent, 2.0, { join = 42 })\n"
            "    canvas.finish()\nend }\n",
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 100, 100)\n"
            "    canvas.text(0, 0, \"hi\", theme.text, { size = \"large\" })\n"
            "    canvas.finish()\nend }\n",
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 100, 100)\n"
            "    canvas.scale(\"two\")\n"
            "    canvas.finish()\nend }\n",
        };
        for (const char* src : bad_sources) {
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
            CHECK_FALSE(res.ok());
            CHECK(res.diagnostic.code == caliper_codes::kPieceUiTypeError);
        }
    }
}
