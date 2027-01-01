// The strict checker reports the position of the invalid argument or method.
#include "runtime/interface_engine/ui_piece_check.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>
#include <utility>
#include <vector>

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

TEST_CASE("ui_piece: a call takes a table with a declared type and one without") {
    struct Option {
        const char* type;
        const char* field;
        const char* value;
        const char* call;
        const char* required = "";
    };
    // `wrong` is a value that no field of the list accepts.
    const char* const wrong = "{ {} }";
    const Option options[] = {
        {"SliderOpts", "logarithmic", "true", "local _v, _c = ui.slider('s', 1, 0, 2, opts)"},
        {"SliderOpts", "format", "'%.1f'", "local _a, _b, _c = ui.range('s', 0, 1, 0, 2, opts)"},
        {"InputTextOpts", "max_length", "8", "local _v, _c = ui.input_text('s', 'a', opts)"},
        {"TableOpts", "borders", "true", "if ui.begin_table('t', 2, opts) then ui.end_table() end"},
        {"TableSourceRowsOpts", "row_height", "20", "ui.table_source_rows('t', opts)"},
        {"AreaOpts", "border", "true", "ui.area('a', 0, 0, 9, 9, opts, function() end)"},
        {"PlotOpts", "height", "90", "if plot.begin('p', opts) then plot.finish() end"},
        {"PlotScatter3DOpts", "z", "'depth'", "plot.scatter3d('p', 'points', opts)"},
        {"PlotDragOpts", "size", "4", "local _x, _y, _c = plot.drag_point(1, 0, 0, opts)"},
        {"DragOpts", "radius", "4", "local _x, _y, _d = canvas.drag('d', 0, 0, opts)"},
        {"BrushOpts", "draw", "true", "local _k, _s = canvas.brush('b', opts)"},
        {"LassoOpts", "draw", "true", "local _k, _s = canvas.lasso('l', opts)"},
        {"CursorSetOpts", "step", "2", "cursor.set(opts)"},
        {"AnimOpts", "duration", "0.5", "local _v = anim.value('v', 1, opts)"},
        {"SceneOpts", "half_height", "1.5", "if scene.begin('v', 64, 64, opts) then scene.finish() end"},
        {"TensorData", "dtype", "'f32'", "plot.heatmap('h', opts)", "shape = { 1, 1 }, values = { 0 }, "},
        {"TensorData", "dtype", "'f32'", "ui.image('i', opts)", "shape = { 1, 1 }, values = { 0 }, "},
        {"TensorData", "dtype", "'f32'", "canvas.image(0, 0, 9, 9, opts)", "shape = { 1, 1 }, values = { 0 }, "},
    };
    // The table stands on line 2, an assignment to its field on line 3 and the call on line 4.
    const auto check = [](const std::string& table, const std::string& assignment, const Option& option) {
        return caliper_ui::check_and_compile_ui_piece(
            "return { draw = function(_ctx: UiContext): ()\n"
            "    local " + table + "\n"
            "    " + assignment + "\n"
            "    " + option.call + "\n"
            "end }\n");
    };
    for (const Option& option : options) {
        const std::string type = option.type;
        CAPTURE(type);
        const std::string field = option.field;
        const std::string start = std::string("{ ") + option.required + field + " = ";
        const std::string filled = start + option.value + " }";
        const std::string assignment = "opts." + field + " = " + option.value;
        for (const auto& accepted : {
                 check("opts = " + filled, "", option),
                 check("opts = " + filled, assignment, option),
                 check("opts: " + type + " = " + filled, assignment, option),
             })
            CHECK_MESSAGE(accepted.ok(), accepted.diagnostic.message);

        const std::string refused = start + wrong + " }";
        const auto undeclared = check("opts = " + refused, "", option);
        CHECK(undeclared.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(undeclared.diagnostic.line == 4);
        const auto declared = check("opts: " + type + " = " + refused, "", option);
        CHECK(declared.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(declared.diagnostic.line == 2);
        // A text names a source in place of tensor data. No call takes a text in place of its options.
        const auto text = check("opts = 'text'", "", option);
        CHECK(text.ok() == (type == "TensorData"));
        if (!text.ok())
            CHECK(text.diagnostic.line == 4);
    }
}

TEST_CASE("ui_piece: a key that the type of a table does not declare is a finding at its place") {
    using Place = std::pair<int, int>;
    const auto places = [](const std::string& body) {
        const auto checked = caliper_ui::check_and_compile_ui_piece(
            "return { draw = function(_ctx: UiContext): ()\n" + body + "\nend }\n");
        std::vector<Place> found;
        // The type check itself refuses some of these tables.
        if (!checked.ok()) found.push_back({checked.diagnostic.line, checked.diagnostic.column});
        for (const auto& finding : checked.lint)
            if (finding.code == "piece.ui_lint_invalid_options") found.push_back({finding.line, finding.column});
        return found;
    };
    struct Row {
        const char* call;
        const char* fields = "";
        bool list = false;  // a list is also valid at this position
    };
    for (const Row row : {
             Row{"local _v, _c = ui.slider('s', 1, 0, 2, TABLE)"},
             Row{"local _x, _y, _c = ui.range('s', 0, 1, 0, 2, TABLE)"},
             Row{"local _v, _c = ui.input_text('s', 'a', TABLE)"},
             Row{"if ui.begin_table('t', 2, TABLE) then ui.end_table() end"},
             Row{"ui.table_headers_row({ TABLE })", "col = 1, color = 3, "},
             Row{"ui.table_source_rows('t', TABLE)"},
             Row{"ui.area('a', 0, 0, 9, 9, TABLE, function() end)"},
             Row{"local _r = ui.image('a', { 1 }, 1, 1, TABLE)"},
             Row{"local _r = ui.image('a', TABLE)", "shape = { 1, 1 }, dtype = 'f32', values = { 1 }, ", true},
             Row{"canvas.image(0, 0, 9, 9, 'source', TABLE)"},
             Row{"if plot.begin('p', TABLE) then plot.finish() end"},
             Row{"plot.line('l', { 1, 2 }, TABLE)", "", true},
             Row{"plot.line('l', { 1, 2 }, { 1, 2 }, TABLE)"},
             Row{"plot.scatter('l', { 1, 2 }, { 1, 2 }, TABLE)"},
             Row{"plot.scatter('l', 'source', TABLE)", "size_col = 'loss', line_weight = 2, ", true},
             Row{"plot.scatter3d('l', 'source', TABLE)", "x = 1, y = 2, z = 3, "},
             Row{"plot.bars('l', { 1, 2 }, TABLE)", "", true},
             Row{"plot.shaded('l', { 1, 2 }, { 1, 2 }, TABLE)", "", true},
             Row{"plot.vline('l', 1, TABLE)"},
             Row{"plot.heatmap('h', { 1 }, 1, 1, TABLE)"},
             Row{"local _x, _c = plot.drag_line_x(1, 0, TABLE)"},
             Row{"canvas.fill(1, TABLE)"},
             Row{"canvas.line(0, 0, 9, 9, 1, 1, TABLE)"},
             Row{"canvas.text(0, 0, 'a', 1, TABLE)"},
             Row{"canvas.mark(1, 0, 0, TABLE)"},
             Row{"local _x, _y, _d = canvas.drag('d', 0, 0, TABLE)"},
             Row{"local _k, _s = canvas.brush('b', TABLE)"},
             Row{"local _k, _s = canvas.lasso('b', { marks = { TABLE } })", "key = 1, x = 0, y = 0, "},
             Row{"if scene.begin('v', 64, 64, TABLE) then scene.finish() end"},
             Row{"scene.points('p', TABLE)", "xs = { 1 }, ys = { 1 }, "},
             Row{"scene.lines('p', TABLE)", "xs = { 1, 2 }, ys = { 1, 2 }, "},
             Row{"picks.select(TABLE)", "key = 1, "},
             Row{"cursor.set(TABLE)", "step = 1, "},
             Row{"local _v = anim.value('v', 1, TABLE)"},
             Row{"axis.draw_x(0, 0, 90, 0, 1, TABLE)"},
             Row{"colorbar.draw(0, 0, 90, 9, 'viridis', 0, 1, TABLE)"},
             Row{"local _k = legend.draw(0, 0, 90, { TABLE })", "label = 'a', "},
             Row{"local _k = legend.draw(0, 0, 90, { { label = 'a' } }, TABLE)"},
             Row{"local _k = class_bars.draw(0, 0, 90, 90, { 1 }, TABLE)"},
             Row{"local _s = tensor_view.draw('v', 0, 0, 90, 90, { 1 }, TABLE)"},
         }) {
        const std::string call = row.call;
        const std::string start = std::string("{ ") + row.fields;
        const std::size_t at = call.find("TABLE");
        const auto with = [&](const std::string& item) { return places(std::string(call).replace(at, 5, start + item + "}")); };
        const std::vector<Place> place{{2, static_cast<int>(at + start.size()) + 1}};
        CHECK(with("") == std::vector<Place>{});
        CHECK(with("unknown = 1 ") == place);
        CHECK(with("7 ") == (row.list ? std::vector<Place>{} : place));
    }

    const std::string begin = "\nif scene.begin('v', 9, 9, opts) then scene.finish() end";
    CHECK(places("local opts: SceneOpts = { unknown = 1 }" + begin) == std::vector<Place>{{2, 27}});
    CHECK(places("local opts = { half_height = 1, unknown = 1 }" + begin) == std::vector<Place>{{2, 33}});
    CHECK(places("local opts = {}\nopts.half_height = 1\nopts.unknown = 1" + begin) == std::vector<Place>{{4, 6}});
    CHECK(places("local opts = { ['unknown'] = 1 }" + begin + begin) == std::vector<Place>{{2, 17}});
    CHECK(places("local items = { { label = 'a', unknown = 1 } }\nlocal _k = legend.draw(0, 0, 90, items)") ==
          std::vector<Place>{{2, 32}});

    // The rule reads the tables that the script makes for a type of the definitions.
    for (const char* body : {
             "local opts: any = { unknown = 1 }\nif scene.begin('v', 9, 9, opts) then scene.finish() end",
             "local opts: StrokeOpts = { cap = 'round' }\ncanvas.fill(1, opts)",
             "for _, row in { { key = 1, name = 'a' } } do picks.select(row) end",
             "type Own = { a: number? }\nlocal own: Own = { b = 1 }\nui.text(tostring(own.a))",
             "local seen = { a = 1 }\nfor name in pairs(seen) do ui.text(tostring(name)) end\nui.text(tostring(table.isfrozen({ a = 1 })))",
             "cmd.run('run.pause', { op = 'pause' })",
         })
        CHECK(places(body) == std::vector<Place>{});
}

TEST_CASE("ui_piece: a call with several overloads takes a value of type any") {
    const auto check = [](const std::string& body) {
        return caliper_ui::check_and_compile_ui_piece(
            "return { draw = function(_ctx: UiContext): ()\n" + body + "\nend }\n");
    };
    for (const char* call : {
             "plot.line('p', { 1 }, state.get('v'))",
             "plot.line('p', state.get('v'), { 1 })",
             "plot.scatter('p', state.get('v'))",
             "plot.scatter('p', state.get('v'), state.get('v'))",
             "plot.bars('p', state.get('v'))",
             "plot.bars('p', { 1 }, state.get('v'))",
             "plot.shaded('p', { 1 }, { 1 }, state.get('v'))",
         }) {
        CAPTURE(call);
        const auto accepted = check(call);
        CHECK_MESSAGE(accepted.ok(), accepted.diagnostic.message);
    }
    // The other arguments keep their check.
    for (const char* call : {
             "plot.line('p', state.get('v'), true)",
             "plot.line('p', true, state.get('v'))",
             "plot.bars(1, state.get('v'))",
             "plot.shaded('p', { 1 }, true, state.get('v'))",
         }) {
        CAPTURE(call);
        const auto refused = check("plot.bars('p', state.get('v'))\n" + std::string(call));
        CHECK(refused.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK(refused.diagnostic.line == 3);
    }
}

namespace {

using Place = std::pair<int, int>;

std::vector<Place> invalid_options(const std::string& body) {
    const auto checked = caliper_ui::check_and_compile_ui_piece(
        "return { draw = function(_ctx: UiContext): ()\n" + body + "\nend }\n");
    CHECK_MESSAGE(checked.ok(), checked.diagnostic.message);
    std::vector<Place> found;
    for (const auto& finding : checked.lint)
        if (finding.code == caliper_codes::kPieceUiLintInvalidOptions) found.push_back({finding.line, finding.column});
    return found;
}

}  // namespace

TEST_CASE("ui_piece: a text in place of an option table is a finding at its place") {
    // The draw body starts on line 2. The first character of TEXT marks the argument column.
    for (const std::string call : {
             "canvas.fill(1, TEXT)",
             "canvas.rect_filled(0, 0, 9, 9, theme.accent, TEXT)",
             "canvas.stroke(1, 1, TEXT)",
             "canvas.text(0, 0, 'a', 1, TEXT)",
             "canvas.mark(1, 0, 0, TEXT)",
             "local _hit = canvas.mark(0, 0, 9, 9, TEXT)",
             "canvas.image(0, 0, 9, 9, 'source', TEXT)",
             "local _input = ui.image('i', 'source', TEXT)",
             "local _input = ui.image('i', { 1 }, 1, 1, TEXT)",
             "plot.line('p', { 1 }, TEXT)",
             "plot.scatter('p', { 1 }, { 1 }, TEXT)",
             "plot.scatter('p', 'source', TEXT)",
             "plot.bars('p', { 1 }, TEXT)",
             "plot.shaded('p', { 1 }, { 1 }, TEXT)",
             "plot.vline('p', 1, TEXT)",
             "plot.heatmap('p', 'source', TEXT)",
             "scene.points('p', TEXT)",
             "scene.lines('p', TEXT)",
             "axis.draw_x(0, 0, 9, 0, 1, TEXT)",
             "colorbar.draw(0, 0, 9, 9, 'greys', 0, 1, TEXT)",
             "local _key = legend.draw(0, 0, 9, { { label = 'a' } }, TEXT)",
             "local _bar = class_bars.draw(0, 0, 9, 9, { 1 }, TEXT)",
             "local _view = tensor_view.draw('v', 0, 0, 9, 9, { 1 }, TEXT)",
         }) {
        CAPTURE(call);
        const std::size_t at = call.find("TEXT");
        CHECK(invalid_options(std::string(call).replace(at, sizeof("TEXT") - 1, "'pixels'")) ==
              std::vector<Place>{{2, static_cast<int>(at) + 1}});
    }
    CHECK(invalid_options("local space = tostring(1)\ncanvas.fill(1, space)") == std::vector<Place>{{3, 16}});
    CHECK(invalid_options("canvas.fill(1, tostring(1))") == std::vector<Place>{{2, 16}});
    CHECK(invalid_options("local options: FillOpts = 'pixels'\ncanvas.fill(1, options)") == std::vector<Place>{{2, 27}});
    CHECK(invalid_options("local function options(): FillOpts return 'pixels' end\ncanvas.fill(1, options())") ==
          std::vector<Place>{{2, 43}});

    for (const char* body : {
             "canvas.text(0, 0, 'a', 1, true)",
             "plot.bars('p', 'source')",
             "plot.scatter('p', 'source', { size = 2 })",
             "local name = tostring(1)\nplot.vline('p', 1, name and { color = 1 } or nil)",
             "local name = tostring(1)\nlocal options: PlotSpec = name and { color = 1 } or {}\nplot.vline('p', 1, options)",
             "local name = tostring(1)\ncanvas.fill(1, if name == 'a' then { space = 'plot' } else nil)",
             "local options: any = 'pixels'\ncanvas.fill(1, options)",
             "type Own = { read a: number? }\nlocal function draw(own: Own) ui.text(tostring(own.a)) end\ndraw('a')",
         })
        CHECK(invalid_options(body) == std::vector<Place>{});
}

TEST_CASE("ui_piece: a wrong value in the style of a plot call is a finding at its place") {
    struct Row {
        const char* call;
        const char* wrong;
        const char* valid;
    };
    // The draw body starts on line 2. VALUE marks the first column of the field value or list item.
    for (const Row row : {
             Row{"plot.line('l', { 1, 2 }, { color = VALUE })", "'red'", "theme.accent"},
             Row{"plot.line('l', { 1, 2 }, { line_weight = VALUE })", "true", "if theme.accent > 1 then 2 else nil"},
             Row{"plot.line('l', { 1, 2 }, { line_weight = VALUE })", "'2'", "2"},
             Row{"plot.line('l', { 1, 2 }, { horizontal = VALUE })", "1", "false"},
             Row{"plot.line('l', { 1, 2 }, { keys = VALUE })", "'a'", "{ 1, 2 }"},
             Row{"plot.line('l', { 1, 2 }, { keys = { VALUE } })", "true", "'a'"},
             Row{"plot.bars('l', { 1, 2 }, { bar_size = VALUE })", "{ 1 }", "state.get('size')"},
             Row{"plot.shaded('l', { 1, 2 }, { 1, 2 }, { marker = VALUE })", "2", "'circle'"},
             Row{"plot.scatter('l', 'source', { size = VALUE })", "'big'", "4"},
             Row{"plot.scatter('l', 'source', { size_col = VALUE })", "true", "'loss'"},
             Row{"plot.scatter('l', 'source', { color_col = VALUE })", "false", "1"},
         }) {
        CAPTURE(row.call);
        const std::string call = row.call;
        const std::size_t at = call.find("VALUE");
        CAPTURE(row.wrong);
        const auto with = [&](const char* value) {
            return invalid_options(std::string(call).replace(at, sizeof("VALUE") - 1, value));
        };
        CHECK(with(row.wrong) == std::vector<Place>{{2, static_cast<int>(at) + 1}});
        CHECK(with(row.valid) == std::vector<Place>{});
    }
    // A local table can supply the value at its declaration or in a later assignment.
    CHECK(invalid_options("local style = { color = 'red' }\nplot.line('l', { 1, 2 }, style)") == std::vector<Place>{{2, 25}});
    CHECK(invalid_options("local style = {}\nstyle.color = 'red'\nplot.line('l', { 1, 2 }, style)") == std::vector<Place>{{3, 15}});
    for (const char* call : {
             "plot.line('l', { 1, 2 }, { 3, 4 })",
             "plot.bars('l', { 1, 2 }, { 3, 4 })",
             "plot.shaded('l', { 1, 2 }, { 3, 4 }, 0)",
             "plot.scatter('l', 'source', { size_col = 1, color_col = 'loss', marker = 'circle' })",
         })
        CHECK(invalid_options(call) == std::vector<Place>{});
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

TEST_CASE("ui_piece: plot calls take typed lists and state values") {
    const auto check = [](const std::string& body) {
        return caliper_ui::check_and_compile_ui_piece(
            "return { draw = function(_ctx: UiContext): ()\n" + body + "\nend }\n");
    };
    for (const char* call : {
             "plot.line('loss', { 1, 2 }, state.get('values'))",
             "local xs = { 1, 2 } local ys: any = state.get('values') plot.line('l', xs, ys)",
             "local xs: any = state.get('values') plot.line('l', xs, { 1, 2 })",
             "local ys: any = state.get('values') plot.line('l', ys)",
             "local xs = { 1, 2 } local ys: any = state.get('values') plot.line('l', xs, ys, { color = 1 })",
             "local xs = { 1, 2 } local ys: { number } = state.get('values') plot.line('l', xs, ys)",
             "plot.heatmap('map', state.get('values'), 2, 2)",
             "ui.image('map', state.get('values'), 2, 2)",
             "plot.scatter('p', { 1 }, { 2 })",
             "plot.bars('p', { 1 })",
             "plot.shaded('p', { 1 }, { 2 }, 0)",
             "local function pair(): (any, { number }) return state.get('v'), { 2 } end plot.line('p', pair())",
         }) {
        CAPTURE(call);
        const auto accepted = check(call);
        CAPTURE(accepted.diagnostic.code);
        CAPTURE(accepted.diagnostic.line);
        CHECK_MESSAGE(accepted.ok(), accepted.diagnostic.message);
    }

    // The assignment on line 3 is the first error after the plot.
    const auto assignment = check("plot.line('loss', { 1, 2 }, state.get('values'))\n"
                                  "local x: number = false\nplot.line('loss')");
    CHECK(assignment.diagnostic.code == caliper_codes::kPieceUiTypeError);
    CHECK(assignment.diagnostic.line == 3);
}

TEST_CASE("ui_piece: invalid plot arguments keep their type error") {
    for (const char* body : {
             "plot.line('loss', state.get('values'), true)",
             "plot.line('loss', { 1, 2 }, true)",
             "plot.line('loss', 'source', { 1, 2 }, { color = 1 })",
             "plot.line('loss')",
             // The last expression supplies both arguments, including the invalid boolean.
             "local function pair(): (any, boolean) return state.get('v'), true end plot.line('p', pair())",
         }) {
        CAPTURE(body);
        const auto refused = caliper_ui::check_and_compile_ui_piece(
            "return { draw = function(_ctx: UiContext): ()\n" + std::string(body) + "\nend }\n");
        CHECK(refused.diagnostic.code == caliper_codes::kPieceUiTypeError);
        CHECK_FALSE(refused.diagnostic.message.empty());
        CHECK(refused.diagnostic.line == 2);
    }
}
