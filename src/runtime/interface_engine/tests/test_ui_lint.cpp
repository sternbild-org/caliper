// The lint reports a piece that breaks a design rule and accepts a piece that keeps the rules.
#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_piece_check.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

TEST_CASE("ui_lint: Class Separation, Stroke Evidence, and Decision Boundary pieces pass with zero findings while mnist_dashboard pieces are flagged") {
    namespace fs = std::filesystem;
    auto read_all = [](const fs::path& p) -> std::string {
        std::ifstream in(p, std::ios::binary);
        REQUIRE_MESSAGE(in.good(), p.string());
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    };
    auto lint_codes = [](const std::vector<caliper_ui::UiLintFinding>& findings) -> std::set<std::string> {
        std::set<std::string> codes;
        for (const auto& f : findings) {
            CHECK_FALSE(f.source.empty());
            CHECK(f.message.find(f.source) != std::string::npos);
            CHECK(f.line >= 1);
            CHECK(f.column >= 1);
            codes.insert(f.code);
        }
        return codes;
    };

    const fs::path repo_root = CALIPER_TEST_SOURCE_ROOT;

    // Every MNIST workspace piece compiles without lint warnings. Each piece folder holds one version.
    std::vector<fs::path> piece_dirs;
    for (const fs::directory_entry& piece : fs::directory_iterator(repo_root / "examples" / "mnist" / "pieces"))
        for (const fs::directory_entry& version : fs::directory_iterator(piece.path())) piece_dirs.push_back(version.path());
    REQUIRE_FALSE(piece_dirs.empty());
    for (const fs::path& dir : piece_dirs) {
        const std::string name = dir.parent_path().filename().string();
        CAPTURE(dir.string());
        const std::string src = read_all(dir / "ui.luau");
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
        CHECK_FALSE(res.bytecode.empty());
        const std::string first_msg =
            res.lint.empty() ? std::string() : (res.lint[0].code + ": " + res.lint[0].message);
        CHECK_MESSAGE(res.lint.empty(), first_msg);
        const caliper_ui::UiPieceAnalysis direct = caliper_ui::analyze_ui_piece(src);
        CHECK(direct.lint.empty());
        if (std::string_view(name) == "mnist_class_axes" ||
            std::string_view(name) == "digit_draw_pad" ||
            std::string_view(name) == "morph_boundary_stage") {
            CHECK(res.analysis.has_continuous_gesture);
        }
    }

    // Old M9 dashboard: mnist_training_control emits stock_chart_stack + button_panel (while ok() stays true).
    {
        const std::string src = read_all(
            repo_root / "tests" / "support" / "fixtures" / "mnist_dashboard" / "pieces" / "mnist_training_control" / "1" / "ui.luau");
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
        CHECK_FALSE(res.bytecode.empty());
        const std::set<std::string> codes = lint_codes(res.lint);
        CHECK(codes == std::set<std::string>{
                           caliper_codes::kPieceUiLintStockChartStack,
                           caliper_codes::kPieceUiLintButtonPanel,
                           caliper_codes::kPieceUiLintRawColor,
                           caliper_codes::kPieceUiLintRawSpacing,
                       });
        CHECK_FALSE(res.analysis.has_continuous_gesture);
        CHECK(res.analysis.slider_written_states == std::vector<std::string>{"lr"});
    }

    // Old M9 dashboard: mnist_probe_digits emits discrete_filter_table (while ok() stays true).
    {
        const std::string src = read_all(
            repo_root / "tests" / "support" / "fixtures" / "mnist_dashboard" / "pieces" / "mnist_probe_digits" / "1" / "ui.luau");
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
        CHECK_FALSE(res.bytecode.empty());
        const std::set<std::string> codes = lint_codes(res.lint);
        CHECK(codes == std::set<std::string>{caliper_codes::kPieceUiLintDiscreteFilterTable,
                                              caliper_codes::kPieceUiLintRawSpacing});
        CHECK_FALSE(res.analysis.has_continuous_gesture);
    }
}

TEST_CASE("ui_lint: synthetic cases cover empty panel, unreadable text, chart stacks, button decks, and filter tables") {
    auto codes_of = [](std::string_view src) -> std::set<std::string> {
        const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(src);
        REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
        std::set<std::string> out;
        for (const auto& f : res.lint) {
            CHECK_FALSE(f.source.empty());
            CHECK(f.message.find(f.source) != std::string::npos);
            out.insert(f.code);
        }
        return out;
    };

    // 1. Empty panel (only query call ui.avail_size).
    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _w, _h = ui.avail_size()
    end,
}
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintEmptyPanel});

    // 2. Unreadable text: size < 9.0 (including <= 0) flagged with ISO 9241-303 source; size = 90 and size = 12 pass.
    for (const std::string bad_size : {"6.0", "0.0", "-4.0", "8.99"}) {
        CAPTURE(bad_size);
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("c", 120, 80)
        canvas.text(4, 4, "tiny", theme.text, { size = )luau" +
                                bad_size + R"luau( })
        canvas.finish()
    end,
}
)luau";
        const caliper_ui::UiCheckResult tiny_res = caliper_ui::check_and_compile_ui_piece(src);
        REQUIRE_MESSAGE(tiny_res.ok(), tiny_res.diagnostic.code << ": " << tiny_res.diagnostic.message);
        REQUIRE(tiny_res.lint.size() == 1u);
        CHECK(tiny_res.lint[0].code == caliper_codes::kPieceUiLintUnreadableText);
        CHECK(tiny_res.lint[0].source == "ISO 9241-303:2011; docs/agents/instrument-design.md#layout-and-readability");
        CHECK(tiny_res.lint[0].message.find(tiny_res.lint[0].source) != std::string::npos);
        CHECK(tiny_res.lint[0].message.find("Text font size " + bad_size + " px is below the 9.0 px minimum") !=
              std::string::npos);
    }

    {
        const caliper_ui::UiCheckResult huge_res = caliper_ui::check_and_compile_ui_piece(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("c", 360, 240)
        canvas.text(4, 4, "huge", theme.text, { size = 90 })
        canvas.finish()
    end,
}
)luau");
        REQUIRE_MESSAGE(huge_res.ok(), huge_res.diagnostic.code << ": " << huge_res.diagnostic.message);
        CHECK(huge_res.lint.empty());
    }

    // scene.points size = 7.5 and plot.bars bar_size = 0.65 must NEVER trigger unreadable_text.
    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local xs: { number } = { 0, 1, 2 }
        local ys: { number } = { 1, 2, 3 }
        if scene.begin("s", 200, 160) then
            scene.points("pts", { xs = xs, ys = ys, size = 7.5 })
            scene.finish()
        end
        if plot.begin("Bars", { height = 140 }) then
            plot.bars("b", xs, ys, { bar_size = 0.65 })
            plot.finish()
        end
        canvas.begin("c", 120, 40)
        canvas.text(4, 4, "ok", theme.text, { size = 12 })
        canvas.finish()
    end,
}
)luau").empty());

    // Also verify analyze_ui_piece ignores `size = 0.65` on plot.bars even if written as `size`.
    {
        const caliper_ui::UiPieceAnalysis a = caliper_ui::analyze_ui_piece(R"luau(
return {
    draw = function(_ctx)
        if plot.begin("Bars") then
            plot.bars("b", { 1, 2 }, { 3, 4 }, { size = 0.65 })
            plot.finish()
        end
    end,
}
)luau");
        CHECK(a.lint.empty());
    }

    // 3. Stock chart stack: 3 simultaneous plots flagged; 3 mutually exclusive branches pass; drag_line_x passes.
    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if plot.begin("A") then plot.finish() end
        if plot.begin("B") then plot.finish() end
        if plot.begin("C") then plot.finish() end
    end,
}
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintStockChartStack});

    CHECK(codes_of(R"luau(
--!strict
local tab = 1
return {
    draw = function(_ctx: UiContext): ()
        if tab == 1 then
            if plot.begin("A") then plot.finish() end
        elseif tab == 2 then
            if plot.begin("B") then plot.finish() end
        else
            if plot.begin("C") then plot.finish() end
        end
    end,
}
)luau").empty());

    CHECK(codes_of(R"luau(
--!strict
local x = 0.5
return {
    draw = function(_ctx: UiContext): ()
        if plot.begin("A") then
            local nx, ch = plot.drag_line_x(1, x)
            if ch then x = nx end
            plot.finish()
        end
        if plot.begin("B") then plot.finish() end
        if plot.begin("C") then plot.finish() end
    end,
}
)luau").empty());

    // 4. Button panel: fader bank without view, looped buttons without view, and run.eval exemption.
    CHECK(codes_of(R"luau(
--!strict
local a, b, c = 0.1, 0.2, 0.3
return {
    draw = function(_ctx: UiContext): ()
        a = ui.slider("A", a, 0, 1)
        b = ui.slider("B", b, 0, 1)
        c = ui.slider("C", c, 0, 1)
    end,
}
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintButtonPanel});

    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        for i = 1, 6 do
            if ui.button("Preset " .. tostring(i)) then
                state.set("preset", i)
            end
        end
    end,
}
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintButtonPanel});

    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("pad", 120, 120)
        canvas.rect_filled(0, 0, 120, 120, theme.deep)
        canvas.finish()
        cmd.run("run.eval", { values = { 1, 2 } })
        cmd.run("run.eval", { values = { 3, 4 } })
        cmd.run("run.eval", { values = { 5, 6 } })
    end,
}
)luau").empty());

    // 5. Discrete filter table: flagged without geometry/continuous control; passes when slider present.
    CHECK(codes_of(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if ui.begin_table("tbl", 2) then
            ui.table_next_row()
            ui.table_next_column()
            ui.selectable("Row 1", false)
            ui.end_table()
        end
    end,
}
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintDiscreteFilterTable});

    CHECK(codes_of(R"luau(
--!strict
local t = 0.5
return {
    draw = function(_ctx: UiContext): ()
        t = ui.slider("Threshold", t, 0, 1)
        if ui.begin_table("tbl", 2) then
            ui.table_next_row()
            ui.table_next_column()
            ui.selectable("Row 1", false)
            ui.end_table()
        end
    end,
}
)luau").empty());

    // 6. Module export forms: `local M = {}; function M.draw(...) end; return M`,
    //    `M.draw = function(...) end`, `return { ["draw"] = fn }`, and indirect export fallback.
    CHECK(codes_of(R"luau(
--!strict
local M = {}
function M.draw(_ctx: UiContext): ()
    if plot.begin("A") then plot.finish() end
    if plot.begin("B") then plot.finish() end
    if plot.begin("C") then plot.finish() end
end
return M
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintStockChartStack});

    CHECK(codes_of(R"luau(
--!strict
local M = {}
M.draw = function(_ctx: UiContext): ()
    if plot.begin("A") then plot.finish() end
    if plot.begin("B") then plot.finish() end
    if plot.begin("C") then plot.finish() end
end
return M
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintStockChartStack});

    CHECK(codes_of(R"luau(
--!strict
local function draw_fn(_ctx: UiContext): ()
    if plot.begin("A") then plot.finish() end
    if plot.begin("B") then plot.finish() end
    if plot.begin("C") then plot.finish() end
end
return { ["draw"] = draw_fn }
)luau") == std::set<std::string>{caliper_codes::kPieceUiLintStockChartStack});

    {
        // Fallback when exported_draw cannot be resolved directly from the return expression.
        const caliper_ui::UiPieceAnalysis indirect = caliper_ui::analyze_ui_piece(R"luau(
local function make_module()
    local function hidden_draw(_ctx)
        if plot.begin("A") then plot.finish() end
        if plot.begin("B") then plot.finish() end
        if plot.begin("C") then plot.finish() end
    end
    return { draw = hidden_draw }
end
return make_module()
)luau");
        CHECK(indirect.max_simultaneous_plots == 3u);
        REQUIRE(indirect.lint.size() == 1u);
        CHECK(indirect.lint[0].code == caliper_codes::kPieceUiLintStockChartStack);
    }

    // 7. Memoized PlotPathAnalyzer counts a 25-level diamond helper call DAG (2^25 paths).
    {
        std::ostringstream dag;
        dag << "--!strict\n";
        dag << "local function f25(): ()\n"
            << "    if plot.begin(\"Leaf\") then plot.finish() end\n"
            << "end\n";
        for (int level = 24; level >= 1; --level) {
            dag << "local function f" << level << "(): ()\n"
                << "    f" << (level + 1) << "()\n"
                << "    f" << (level + 1) << "()\n"
                << "end\n";
        }
        dag << "return {\n"
            << "    draw = function(_ctx: UiContext): ()\n"
            << "        f1()\n"
            << "        f1()\n"
            << "    end,\n"
            << "}\n";
        const std::string dag_src = dag.str();
        const caliper_ui::UiPieceAnalysis analysis = caliper_ui::analyze_ui_piece(dag_src);
        CHECK(analysis.max_simultaneous_plots == (std::size_t{1} << 25));
        bool saw_stack = false;
        for (const auto& f : analysis.lint) {
            if (f.code == caliper_codes::kPieceUiLintStockChartStack) saw_stack = true;
        }
        CHECK(saw_stack);
    }

    // 8. Baked static numeric data tables: 64-number and 128-number tables pass;
    //    129-number and 200-number flat/nested tables emit piece.ui_lint_baked_data once at the outer table.
    {
        auto make_flat_table_script = [](std::size_t n) -> std::string {
            std::ostringstream os;
            os << "--!strict\n"
               << "local DATA: { number } = { ";
            for (std::size_t i = 0; i < n; ++i) {
                if (i > 0) os << ", ";
                if (i % 2 == 0) {
                    os << "-" << i << ".25";
                } else {
                    os << i << ".5";
                }
            }
            os << " }\n"
               << "return {\n"
               << "    draw = function(_ctx: UiContext): ()\n"
               << "        canvas.begin(\"c\", 120, 80)\n"
               << "        canvas.text(4, 4, tostring(#DATA), theme.text)\n"
               << "        canvas.finish()\n"
               << "    end,\n"
               << "}\n";
            return os.str();
        };

        // 64-number palette table passes.
        CHECK(codes_of(make_flat_table_script(64)).empty());

        // Exact cap (128 numbers) passes.
        CHECK(codes_of(make_flat_table_script(128)).empty());

        // 129 numbers triggers piece.ui_lint_baked_data once.
        {
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(make_flat_table_script(129));
            REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
            REQUIRE(res.lint.size() == 1u);
            CHECK(res.lint[0].code == caliper_codes::kPieceUiLintBakedData);
            CHECK(res.lint[0].source == "docs/agents/instrument-design.md#real-tensors-and-published-methods");
            CHECK(res.lint[0].message.find("129 numeric constants (max 128)") != std::string::npos);
            CHECK(res.lint[0].message.find(res.lint[0].source) != std::string::npos);
        }

        // 200-number flat table triggers piece.ui_lint_baked_data once with exact message.
        {
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(make_flat_table_script(200));
            REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
            REQUIRE(res.lint.size() == 1u);
            CHECK(res.lint[0].code == caliper_codes::kPieceUiLintBakedData);
            CHECK(res.lint[0].line == 2);
            CHECK(res.lint[0].message ==
                  "Piece embeds a table literal with 200 numeric constants (max 128); read live tensors through "
                  "sources.tensor or a WGSL bridge and compute evaluations dynamically with cmd.run(\"run.eval\", ...) "
                  "instead of baking static snapshots (source: "
                  "docs/agents/instrument-design.md#real-tensors-and-published-methods).");
        }

        // 200-number nested table (10 rows x 20 numbers) reports once at the outermost table.
        {
            std::ostringstream os;
            os << "--!strict\n"
               << "local GRID: { { number } } = {\n";
            for (int r = 0; r < 10; ++r) {
                os << "    { ";
                for (int c = 0; c < 20; ++c) {
                    if (c > 0) os << ", ";
                    os << (c % 2 == 0 ? "-" : "") << (r * 20 + c) << ".1";
                }
                os << " },\n";
            }
            os << "}\n"
               << "return {\n"
               << "    draw = function(_ctx: UiContext): ()\n"
               << "        canvas.begin(\"c\", 120, 80)\n"
               << "        canvas.text(4, 4, tostring(#GRID), theme.text)\n"
               << "        canvas.finish()\n"
               << "    end,\n"
               << "}\n";
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(os.str());
            REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
            REQUIRE(res.lint.size() == 1u);
            CHECK(res.lint[0].code == caliper_codes::kPieceUiLintBakedData);
            CHECK(res.lint[0].line == 2);
            CHECK(res.lint[0].message.find("200 numeric constants (max 128)") != std::string::npos);
        }

        // Nested tables where inner tables each exceed 128 still report only once at the enclosing table.
        {
            std::ostringstream os;
            os << "--!strict\n"
               << "local SNAP = {\n"
               << "    a = { ";
            for (int i = 0; i < 150; ++i) os << (i > 0 ? ", " : "") << i;
            os << " },\n"
               << "    b = { ";
            for (int i = 0; i < 150; ++i) os << (i > 0 ? ", " : "") << "-" << i;
            os << " },\n"
               << "}\n"
               << "return {\n"
               << "    draw = function(_ctx: UiContext): ()\n"
               << "        canvas.begin(\"c\", 120, 80)\n"
               << "        canvas.text(4, 4, tostring(#SNAP.a), theme.text)\n"
               << "        canvas.finish()\n"
               << "    end,\n"
               << "}\n";
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(os.str());
            REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
            REQUIRE(res.lint.size() == 1u);
            CHECK(res.lint[0].code == caliper_codes::kPieceUiLintBakedData);
            CHECK(res.lint[0].line == 2);
            CHECK(res.lint[0].message.find("300 numeric constants (max 128)") != std::string::npos);
        }

        // Code inside `return { draw = function(...) ... end }` does not count toward the export table,
        // while a baked table declared inside `draw` is still caught.
        {
            std::ostringstream os;
            os << "--!strict\n"
               << "return {\n"
               << "    draw = function(_ctx: UiContext): ()\n"
               << "        canvas.begin(\"c\", 200, 200)\n";
            for (int i = 0; i < 40; ++i) {
                os << "        canvas.rect(" << i << ", " << i << ", 10, 10, theme.accent, 1.0)\n";
            }
            os << "        canvas.finish()\n"
               << "    end,\n"
               << "}\n";
            CHECK(codes_of(os.str()).empty());
        }
        {
            std::ostringstream os;
            os << "--!strict\n"
               << "return {\n"
               << "    draw = function(_ctx: UiContext): ()\n"
               << "        local baked: { number } = { ";
            for (int i = 0; i < 160; ++i) os << (i > 0 ? ", " : "") << i << ".0";
            os << " }\n"
               << "        canvas.begin(\"c\", 120, 80)\n"
               << "        canvas.text(4, 4, tostring(#baked), theme.text)\n"
               << "        canvas.finish()\n"
               << "    end,\n"
               << "}\n";
            const caliper_ui::UiCheckResult res = caliper_ui::check_and_compile_ui_piece(os.str());
            REQUIRE_MESSAGE(res.ok(), res.diagnostic.code << ": " << res.diagnostic.message);
            REQUIRE(res.lint.size() == 1u);
            CHECK(res.lint[0].code == caliper_codes::kPieceUiLintBakedData);
            CHECK(res.lint[0].line == 4);
            CHECK(res.lint[0].message.find("160 numeric constants (max 128)") != std::string::npos);
        }
    }
}

TEST_CASE("ui_lint: interface tokens distinguish style from data and geometry") {
    auto count = [](std::string_view code, std::string_view source) {
        const auto result = caliper_ui::analyze_ui_piece(source);
        return std::count_if(result.lint.begin(), result.lint.end(),
                             [&](const auto& finding) { return finding.code == code; });
    };
    const char* raw_color = caliper_codes::kPieceUiLintRawColor;
    for (const char* source : {
             "return {draw=function() canvas.rect_filled(0,0,50,40,0x000000) end}",
             "local c=0x102030ff return {draw=function() canvas.text(0,0,'x',c) end}",
             "return {draw=function() plot.line('x',{1,2},{color=0xff0000}) end}",
             "return {draw=function() ui.area('a',0,0,1,1,{bg=0x123456},function() end) end}",
             "return {draw=function() canvas.fill(theme.rgba(12,34,56,255)) end}",
             "return {draw=function() canvas.fill(4294967295) end}",
             "return {draw=function() canvas.fill(4.294967295e9) end}",
             "return {draw=function() canvas.fill(0) end}"}) {
        CAPTURE(source);
        CHECK(count(raw_color, source) > 0);
    }
    CHECK(count(raw_color, R"(
        local data = {0x123456, 0xabcdef}
        return {draw=function()
            canvas.rect_filled(0,0,50,40,theme.with_alpha(theme.accent,128))
            canvas.fill(theme.series_color(2))
            canvas.fill(theme.colormap("viridis",0.5))
            canvas.fill(theme.rgba(data[1],data[2],data[1]))
        end}
    )") == 0);
    CHECK(count(raw_color, R"(
        local color = 4294967295
        local alias = color
        color = theme.accent
        alias = theme.text
        return {draw=function() canvas.fill(color) canvas.fill(alias) end}
    )") == 0);
    const char* raw_spacing = caliper_codes::kPieceUiLintRawSpacing;
    for (const char* source : {
             "return {draw=function() ui.indent(12,function() ui.text('x') end) end}",
             "local gap=8 return {draw=function() ui.same_line(0,gap) end}",
             "return {draw=function() ui.dummy(0,12) end}",
             "return {draw=function() ui.area('a',0,0,1,1,{padding=12},function() end) end}"}) {
        CAPTURE(source);
        CHECK(count(raw_spacing, source) == 1);
    }
    CHECK(count(raw_spacing, R"(
        local gap = 8
        local alias = gap
        gap = theme.gap
        if state.get("compact") then alias = theme.space_1 end
        return {draw=function() ui.same_line(0,gap) ui.same_line(0,alias) end}
    )") == 0);
    CHECK(count(raw_spacing, R"(
        return {draw=function()
            ui.same_line(0,0)
            ui.same_line(0,theme.gap)
            ui.dummy(96,96)
            ui.dummy(0,theme.space_2)
            ui.area("a",0,0,1,1,{padding=theme.pad},function() ui.text("x") end)
        end}
    )") == 0);
}

TEST_CASE("ui_lint: manual handle state is distinct from host gestures and freehand strokes") {
    auto manual = [](std::string_view source) {
        const auto result = caliper_ui::analyze_ui_piece(source);
        return std::count_if(result.lint.begin(), result.lint.end(), [](const auto& finding) {
            return finding.code == caliper_codes::kPieceUiLintManualDrag;
        });
    };
    CHECK(manual(R"(
        local dragging = false
        return {draw=function()
            local p=canvas.input()
            if p.pressed and p.hit == "handle" then dragging=true end
            if dragging and p.down then state.set("x",p.x) end
            if p.released then dragging=false end
        end}
    )") == 1);
    CHECK(manual(R"(
        return {draw=function()
            local p=canvas.local_pointer()
            if p.pressed and canvas.hit() == "probe" then state.set("active_drag",true) end
            if state.get("active_drag") and p.down then state.set("probe_x",p.x) end
            if p.released then state.set("active_drag",false) end
        end}
    )") == 1);
    CHECK(manual(R"(
        local active_drag=false
        return {draw=function()
            local p=canvas.local_pointer()
            local dx=p.x-50
            local dy=p.y-50
            if p.pressed and dx*dx+dy*dy<100 then active_drag=true end
            if active_drag and p.down then state.set("x",p.x) end
            if p.released then active_drag=false end
        end}
    )") == 1);
    CHECK(manual(R"(
        local active = nil
        return {draw=function()
            local p=canvas.input()
            if p.pressed and p.hit ~= nil then active=p.hit end
            if active ~= nil and p.down then state.set("x",p.x) end
            if p.released then active=nil end
        end}
    )") == 1);
    CHECK(manual(R"(
        local active = false
        return {draw=function()
            local p=canvas.input()
            if p.pressed and p.hit == "handle" then active=true end
            if active and p.down then state.set("x",p.x) end
            if p.released then active=false end
        end}
    )") == 1);
    CHECK(manual(R"(
        local dragging=false
        local pixels={}
        local last_x=0
        return {draw=function()
            local p=canvas.local_pointer()
            if p.pressed and p.x>=0 and p.x<28 and p.y>=0 and p.y<28 then dragging=true end
            if dragging and p.down then
                pixels[math.floor(p.y)*28+math.floor(p.x)+1]=1
                last_x=p.x
            end
            if p.released then dragging=false end
            canvas.image(0,0,100,100,pixels,28,28)
        end}
    )") == 0);
    CHECK(manual(R"(
        local active=false
        local points={}
        local last_x=0
        return {draw=function()
            local p=canvas.input()
            if p.pressed and p.hit == "drawing_surface" then active=true end
            if active and p.down then
                last_x=p.x
                table.insert(points,{last_x,p.y})
            end
            if p.released then active=false end
        end}
    )") == 0);
    CHECK(manual(R"(
        local dragging=false
        local pixels={}
        return {draw=function()
            local p=canvas.local_pointer()
            if p.down and (dragging or p.hovered) then
                dragging=true
                pixels[math.floor(p.y)*28+math.floor(p.x)+1]=1
            elseif p.released then dragging=false end
            canvas.image(0,0,100,100,pixels,28,28)
        end}
    )") == 0);
    CHECK(manual(R"(
        return {draw=function()
            local x,y,dragging=canvas.drag("handle",0,0)
            if dragging.changed then state.set("x",x) end
            canvas.brush("region")
            canvas.lasso("points")
        end}
    )") == 0);
}
