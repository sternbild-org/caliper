// The data of a blueprint panel made ready to draw (blueprint_prepare.h), headless:
// each primitive over known data, the options, the states in place of data,
// and the bounds with the record of each that applied.
#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/interface_engine/ui_vm.h"
#include "runtime/interface_engine/ui_source_image_rgba.h"
#include <core/blueprint/colormaps.h>
#include "support/interface_engine/test_backend.h"
#include <core/session/panel_data.h>

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/interface_engine/ui_limits.h"

#include <core/session/panel_data.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <vector>

#include "support/interface_engine/test_backend.h"

using namespace caliper_host;
using namespace blueprint_test;
using caliper_builder::DType;

namespace {

PreparedPanel prep(const blueprint::Blueprint& s, const PanelData& d, const PrepareLimits& lim = {}) {
    REQUIRE(!s.panels.empty());
    return prepare_panel(s, s.panels[0], d, lim);
}

bool has_bound(const PreparedPanel& p, const std::string& text) {
    for (const auto& b : p.bounds)
        if (b.find(text) != std::string::npos) return true;
    return false;
}

// A state label is a short noun phrase: no sentence, at most three words.
void check_noun_phrase(const std::string& label) {
    CAPTURE(label);
    CHECK(!label.empty());
    CHECK(label.find('.') == std::string::npos);
    CHECK(std::count(label.begin(), label.end(), ' ') <= 2);
    CHECK(std::isupper((unsigned char)label[0]));
}

const char* kMetrics = "[[source]]\nid = \"m\"\ncatalog = \"table:run\"";
const char* kTensor = "[[source]]\nid = \"w\"\ncatalog = \"tensor:w\"";
// One panel over the tensor, with no options.
const char* kSeriesPanel = "primitive = \"series\"\nbind = { y = \"w\" }";
const char* kHistogramPanel = "primitive = \"histogram\"\nbind = { values = \"w\" }";

struct AxisBackend : caliper_ui::test::Backend {
    std::optional<caliper_ui::UiPlotOptions> axes;
    int cols = 0, rows = 0;
    float left = 0, bottom = 0;
    std::vector<std::string> x_ticks, y_ticks;

    bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions& options) override {
        axes = options;
        return false;
    }

    void canvas_image(float x, float y, float, float h, int w_pixels, int h_pixels, const std::uint32_t*, bool) override {
        left = x;
        bottom = y + h;
        cols = w_pixels;
        rows = h_pixels;
    }

    void canvas_text(float x, float y, std::string_view label, std::uint32_t, bool) override {
        if (x < left) y_ticks.emplace_back(label);
        else if (y > bottom) x_ticks.emplace_back(label);
    }
};

AxisBackend stock_axes(blueprint::Primitive kind, nlohmann::json props) {
    const auto* piece = find_library_ui_component(panel_component_name(kind));
    REQUIRE(piece);
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(piece->ui_source), vm.diagnostic().message);
    caliper_ui::UiFrameInput input;
    // Leave space for every index of the example grid on each axis.
    input.width = 960;
    input.height = 640;
    input.props = std::move(props);
    AxisBackend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE_MESSAGE(result.error.ok(), result.error.message);
    return backend;
}

}  // namespace

TEST_CASE("prepare: the stock series and panel.data use the same default axes") {
    const auto kind = blueprint::Primitive::series;
    const auto bp = one_panel(kTensor, kSeriesPanel);
    const auto input = data({f32("y", "w", {3}, {1, -1, 2})}, kind);
    const auto native = prep(bp, input);
    REQUIRE(native.series.lines.size() == 1);
    const auto stock = stock_axes(kind, nlohmann::json::object());
    REQUIRE(stock.axes);
    CHECK(stock.axes->x_log == native.x_log);
    CHECK(stock.axes->y_log == native.y_log);
    // A log x axis drops the first point. A log y axis drops the second.
    const auto page = caliper_builder::panel_data_result(bp, input, 0).at("data");
    CHECK(page.at("lines").at(0).at("x").at("shape").at(0) == native.series.lines.front().x.size());
}

TEST_CASE("prepare: the stock histogram uses the default count axis") {
    const auto kind = blueprint::Primitive::histogram;
    const auto bp = one_panel(kTensor, kHistogramPanel);
    const auto native = prep(bp, data({f32("values", "w", {2}, {1, 2})}, kind));
    const auto stock = stock_axes(kind, nlohmann::json::object());
    REQUIRE(stock.axes);
    CHECK(stock.axes->y_log == native.y_log);
}

TEST_CASE("prepare: the heatmap example uses the stock image grid and labels every cell") {
    const auto image = stock_axes(blueprint::Primitive::image, nullptr);
    const auto heatmap = stock_axes(blueprint::Primitive::heatmap, nullptr);
    REQUIRE(image.cols > 0);
    REQUIRE(image.rows > 0);
    CHECK(heatmap.cols == image.cols);
    CHECK(heatmap.rows == image.rows);
    CHECK(heatmap.x_ticks == image.x_ticks);
    CHECK(heatmap.y_ticks == image.y_ticks);
    CHECK(image.x_ticks.size() == static_cast<std::size_t>(image.cols));
    CHECK(image.y_ticks.size() == static_cast<std::size_t>(image.rows));
}

TEST_CASE("prepare: a series of two columns over an x column") {
    const blueprint::Blueprint s = one_panel(kMetrics, "primitive = \"series\"\nbind = { x = \"m.step\", y = [\"m.loss\", \"m.acc\"] }\n"
                                             "options = { y_log = true }");
    const PreparedPanel p = prep(s, data({column("x", "m.step", {0, 1, 2, 3}), column("y", "m.loss", {2.0, 1.0, 0.5, 0.0}, 0),
                                          column("y", "m.acc", {0.1, 0.2, nullptr, 0.4}, 1)},
                                         blueprint::Primitive::series));
    REQUIRE(p.state.ready());
    REQUIRE(p.series.lines.size() == 2);
    CHECK(p.series.lines[0].name == "loss");
    CHECK(p.series.lines[1].name == "acc");
    // A zero has no place on a log axis; a null is no value.
    CHECK(p.series.lines[0].y == std::vector<double>{2.0, 1.0, 0.5});
    CHECK(p.series.lines[1].x == std::vector<double>{0, 1, 3});
    CHECK(p.x_label == "step");
    CHECK(p.y_label.empty());   // two lines: the legend names them
    CHECK(p.title == "loss, acc");
    CHECK(p.info == "4 steps  2 lines");
}

TEST_CASE("prepare: a series over the index, from a rank-1 and a rank-2 tensor") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"series\"\nbind = { y = \"w\" }\noptions = { y_label = \"p\" }");
    {
        const PreparedPanel p = prep(s, data({f32("y", "w", {3}, {0.5f, 0.25f, 0.125f})}, blueprint::Primitive::series));
        REQUIRE(p.series.lines.size() == 1);
        CHECK(p.series.x_index);
        CHECK(p.series.lines[0].x == std::vector<double>{0, 1, 2});
        CHECK(p.x_label == "step");
        CHECK(p.y_label == "p");
        CHECK(p.info == "3 steps  last 0.125");
    }
    {
        const PreparedPanel p = prep(s, data({f32("y", "w", {2, 3}, {1, 2, 3, 4, 5, 6})}, blueprint::Primitive::series));
        REQUIRE(p.series.lines.size() == 2);
        CHECK(p.series.lines[1].name == "w[1]");
        CHECK(p.series.lines[1].y == std::vector<double>{4, 5, 6});
    }
}

TEST_CASE("prepare: a long series is decimated to an envelope that keeps its spikes") {
    const blueprint::Blueprint s = one_panel(kTensor, kSeriesPanel);
    std::vector<float> v(100000);
    for (size_t i = 0; i < v.size(); ++i) v[i] = (float)std::sin((double)i / 1000.0);
    v[54321] = 25.0f;   // one spike
    const PreparedPanel p = prep(s, data({f32("y", "w", {100000}, v)}, blueprint::Primitive::series));
    REQUIRE(p.series.lines.size() == 1);
    const SeriesLine& l = p.series.lines[0];
    CHECK(l.count == 100000);
    CHECK(l.y.size() <= 2 * 2048);
    CHECK(l.y.size() > 2048);
    CHECK(*std::max_element(l.y.begin(), l.y.end()) == 25.0);
    CHECK(has_bound(p, "decimated from 100000"));
    // At the limit nothing is decimated.
    const PreparedPanel q = prep(s, data({f32("y", "w", {8192}, std::vector<float>(8192, 1.0f))}, blueprint::Primitive::series));
    CHECK(q.series.lines[0].y.size() == 8192);
    CHECK(q.bounds.empty());
}

TEST_CASE("prepare: a heatmap's colours are the colormap's, over the range") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"heatmap\"\nbind = { values = \"w\" }\n"
                                            "options = { colormap = \"magma\", x_label = \"Key\" }");
    const PreparedPanel p = prep(s, data({f32("values", "w", {2, 3}, {0, 1, 2, 3, 4, 5})}, blueprint::Primitive::heatmap));
    REQUIRE(p.state.ready());
    const PreparedGrid& g = p.grid;
    CHECK(g.rows == 2);
    CHECK(g.cols == 3);
    CHECK(g.vmin == 0.0f);
    CHECK(g.vmax == 5.0f);
    const uint32_t* lut = blueprint_colormap_lut(kCmapMagma);
    auto px = [&](int r, int c) {
        const uint8_t* q = &g.rgba[((size_t)r * g.cols + c) * 4];
        return (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24;
    };
    CHECK(px(0, 0) == lut[0]);
    CHECK(px(1, 2) == lut[255]);
    CHECK(p.info == "2\xC3\x97" "3  0 \xE2\x80\xA6 5");
    CHECK(p.x_label == "Key");

    // A fixed range clamps, and a flat tensor widens by a half each way.
    const blueprint::Blueprint r = one_panel(kTensor, "primitive = \"heatmap\"\nbind = { values = \"w\" }\noptions = { range = [0.0, 1.0] }");
    const PreparedPanel q = prep(r, data({f32("values", "w", {1, 2}, {-3, 7})}, blueprint::Primitive::heatmap));
    CHECK(q.grid.vmin == 0.0f);
    CHECK(q.grid.vmax == 1.0f);
    const PreparedPanel flat = prep(s, data({f32("values", "w", {2, 2}, {2, 2, 2, 2})}, blueprint::Primitive::heatmap));
    CHECK(flat.grid.vmin == 1.5f);
    CHECK(flat.grid.vmax == 2.5f);
}

TEST_CASE("prepare: a heatmap past the texture side is sampled at a stride") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"heatmap\"\nbind = { values = \"w\" }");
    PrepareLimits lim;
    lim.max_texture_side = 4;
    const PreparedPanel p = prep(s, data({f32("values", "w", {10, 3}, std::vector<float>(30, 1.0f))}, blueprint::Primitive::heatmap), lim);
    CHECK(p.grid.stride_r == 3);
    CHECK(p.grid.rows == 4);
    CHECK(p.grid.cols == 3);
    CHECK(p.grid.source_rows == 10);
    CHECK(has_bound(p, "heatmap sampled from 10x3 to 4x3"));
}

TEST_CASE("prepare: an image of u8 RGB and a one-channel float image") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"image\"\nbind = { values = \"w\" }");
    const std::vector<uint8_t> rgb = {255, 0, 0, 0, 0, 255};
    const PreparedPanel p = prep(s, data({tensor<uint8_t>("values", "w", DType::u8, {1, 2, 3}, rgb)}, blueprint::Primitive::image));
    REQUIRE(p.state.ready());
    CHECK(p.grid.channels == 3);
    CHECK(p.grid.rgba == std::vector<uint8_t>{255, 0, 0, 255, 0, 0, 255, 255});
    CHECK(p.info == "1\xC3\x97" "2 RGB");
    const PreparedPanel g = prep(s, data({f32("values", "w", {1, 2}, {0.0f, 1.0f})}, blueprint::Primitive::image));
    CHECK(g.grid.colormap == kCmapGreys);
    CHECK(g.grid.rgba == std::vector<uint8_t>{0, 0, 0, 255, 255, 255, 255, 255});
    // A four-dimensional tensor does not fit.
    const PreparedPanel bad = prep(s, data({f32("values", "w", {1, 1, 1, 1}, {0.0f})}, blueprint::Primitive::image));
    CHECK(bad.state.kind == PanelStateKind::mismatch);
}

TEST_CASE("prepare: an omitted map in a widget, canvas or stock image uses the blueprint intensity map") {
    struct Images : caliper_ui::test::Backend {
        std::string widget, canvas, example;

        caliper_ui::UiCanvasInput image_source(std::string_view, const caliper_ui::UiSourceImageRequest& request,
                                                float, float) override {
            widget = request.colormap;
            return {};
        }
        caliper_ui::UiSourceMarkPick canvas_image_source(float, float, float, float,
                                                         const caliper_ui::UiSourceImageRequest& request) override {
            canvas = request.colormap;
            return {};
        }
        void canvas_image_ex(float, float, float, float, int, int, const std::uint32_t*,
                             const caliper_ui::UiImageOptions& options) override {
            example = options.colormap;
        }
    } images;
    const auto& names = blueprint::colormap_names();
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"(
        return { draw = function(_ctx: UiContext)
            ui.image("example", "pixels")
            canvas.begin("example", 100, 100)
            canvas.image(0, 0, 100, 100, "pixels")
            canvas.finish()
        end }
    )"));
    caliper_ui::UiFrameInput input;
    input.width = 640;
    input.height = 400;
    const std::uint8_t pixels[] = {0, 1};
    auto& raw = input.raw_sources["pixels"];
    raw.dtype = caliper_ui::UiRawDType::u8;
    raw.shape = {1, 2};
    raw.data = pixels;
    raw.byte_len = sizeof(pixels);
    REQUIRE(vm.frame(input, images).ok());
    CHECK(images.widget == names.at(kCmapGreys));
    CHECK(images.canvas == names.at(kCmapGreys));

    const auto* piece = find_library_ui_component("panel_image");
    REQUIRE(piece);
    REQUIRE(vm.load(piece->ui_source));
    REQUIRE(vm.frame(input, images).ok());
    CHECK(images.example == names.at(kCmapGreys));
}

TEST_CASE("prepare: an empty or unknown map at the raster stage uses the lookup fallback") {
    const std::uint8_t pixels[] = {0, 1};
    caliper_ui::UiSourceImageRequest request;
    request.source.dtype = caliper_ui::UiRawDType::u8;
    request.source.shape = {1, 2};
    request.source.data = pixels;
    request.source.byte_len = sizeof(pixels);
    auto render = [&](const std::string& name) {
        request.colormap = name;
        int width = 0, height = 0;
        std::vector<std::uint8_t> rgba;
        REQUIRE(caliper_ui::render_source_image_cpu_rgba(request, &width, &height, &rgba));
        return rgba;
    };
    const auto fallback = render(blueprint::colormap_names().at(kCmapViridis));
    CHECK(render("") == fallback);
    CHECK(render("unknown") == fallback);
    CHECK(render(blueprint::colormap_names().at(kCmapGreys)) != fallback);
}

TEST_CASE("prepare: points from positions and from columns, with colour and size") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\", color = \"w\" }\n"
                                            "options = { colormap = \"rdbu\" }");
    const PreparedPanel p = prep(s, data({f32("positions", "w", {3, 3}, {0, 0, 0, 1, 1, 1, 2, 2, 2}),
                                          f32("color", "w", {3}, {0, 1, 2})},
                                         blueprint::Primitive::points));
    REQUIRE(p.state.ready());
    CHECK(p.points.three_d);
    CHECK(p.points.x.size() == 3);
    CHECK(p.points.rgba.front() == blueprint_colormap_lut(kCmapRdbu)[0]);
    CHECK(p.points.rgba.back() == blueprint_colormap_lut(kCmapRdbu)[255]);
    CHECK(p.x_label == "x");
    CHECK(p.z_label == "z");
    CHECK(p.info == "3 points  3-D");

    const blueprint::Blueprint c = one_panel(kMetrics, "primitive = \"points\"\nbind = { x = \"m.step\", y = \"m.v\", size = \"m.v\" }");
    const PreparedPanel q = prep(c, data({column("x", "m.step", {0, 1, 2}), column("y", "m.v", {1.0, 2.0, 3.0}),
                                          column("size", "m.v", {1.0, 2.0, 3.0})},
                                         blueprint::Primitive::points));
    REQUIRE(q.state.ready());
    CHECK_FALSE(q.points.three_d);
    CHECK(q.points.scale == std::vector<float>{0.5f, 1.25f, 2.0f});
    CHECK(q.x_label == "step");
    CHECK(q.title == "v by step");
}

TEST_CASE("prepare: integer class labels take the categorical palette, other colours the colormap") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\", color = \"w\" }\n"
                                            "options = { colormap = \"rdbu\" }");
    const std::vector<float> pos = {0, 0, 1, 1, 2, 2, 3, 3};
    {
        // Labels of an integer dtype, few and whole: classes, in the live
        // views' palette, and the colormap does not apply.
        const std::vector<int64_t> labels = {0, 3, 3, 7};
        const PreparedPanel p = prep(s, data({f32("positions", "w", {4, 2}, pos),
                                              tensor<int64_t>("color", "w", DType::i64, {4}, labels)},
                                             blueprint::Primitive::points));
        REQUIRE(p.state.ready());
        CHECK(p.points.classes == std::vector<int>{0, 3, 7});
        CHECK(p.points.rgba == std::vector<uint32_t>{blueprint_class_color(0), blueprint_class_color(3), blueprint_class_color(3),
                                                     blueprint_class_color(7)});
        CHECK(blueprint_class_color(16) == blueprint_class_color(0));
        CHECK(p.info == "4 points  2-D  3 classes");
    }
    {
        // The same values as floats are values, through the colormap.
        const PreparedPanel p = prep(s, data({f32("positions", "w", {4, 2}, pos), f32("color", "w", {4}, {0, 3, 3, 7})},
                                             blueprint::Primitive::points));
        CHECK(p.points.classes.empty());
        CHECK(p.points.rgba.front() == blueprint_colormap_lut(kCmapRdbu)[0]);
    }
    {
        // Seventeen distinct integers, or a negative one, are values too.
        std::vector<float> many;
        std::vector<int64_t> ids;
        for (int i = 0; i < 17; ++i) {
            many.insert(many.end(), {(float)i, (float)i});
            ids.push_back(i);
        }
        const PreparedPanel p = prep(s, data({f32("positions", "w", {17, 2}, many),
                                              tensor<int64_t>("color", "w", DType::i64, {17}, ids)},
                                             blueprint::Primitive::points));
        CHECK(p.points.classes.empty());
        const std::vector<int64_t> neg = {-1, 0, 1, 2};
        const PreparedPanel q = prep(s, data({f32("positions", "w", {4, 2}, pos),
                                              tensor<int64_t>("color", "w", DType::i64, {4}, neg)},
                                             blueprint::Primitive::points));
        CHECK(q.points.classes.empty());
    }
    {
        // A column of an integer type holds labels as well.
        const blueprint::Blueprint c = one_panel(kMetrics, "primitive = \"points\"\nbind = { x = \"m.x\", y = \"m.y\", color = \"m.k\" }");
        SlotData k = column("color", "m.k", {1, 2, 1});
        k.columns = {{"k", "BIGINT"}};
        const PreparedPanel p = prep(c, data({column("x", "m.x", {0.0, 1.0, 2.0}), column("y", "m.y", {0.0, 1.0, 2.0}), k},
                                             blueprint::Primitive::points));
        CHECK(p.points.classes == std::vector<int>{1, 2});
    }
}

TEST_CASE("prepare: a cloud past max_points is sampled at a stride") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\" }");
    std::vector<float> pos(250000 * 2, 0.5f);
    const PreparedPanel p = prep(s, data({f32("positions", "w", {250000, 2}, pos)}, blueprint::Primitive::points));
    CHECK(p.points.total == 250000);
    CHECK(p.points.stride == 3);
    CHECK(p.points.x.size() == 83334);
    CHECK(has_bound(p, "points sampled from 250000 at a stride of 3"));
}

TEST_CASE("prepare: a histogram counts in its bins and range") {
    const blueprint::Blueprint s = one_panel(kTensor, "primitive = \"histogram\"\nbind = { values = \"w\" }\n"
                                            "options = { bins = 4, range = [0.0, 4.0] }");
    const PreparedPanel p = prep(s, data({f32("values", "w", {2, 4}, {0.0f, 0.5f, 1.0f, 2.5f, 3.9f, 4.0f, 9.0f, NAN})},
                                         blueprint::Primitive::histogram));
    REQUIRE(p.state.ready());
    CHECK(p.histogram.counts == std::vector<double>{2, 1, 1, 2});
    CHECK(p.histogram.outside == 1);
    CHECK(p.histogram.total == 6);
    CHECK(p.y_label == "count");
    CHECK(has_bound(p, "1 values outside the range"));
    CHECK(p.info == "4 bins  0 \xE2\x80\xA6 4  n 6");
}

TEST_CASE("panel.data and the native grid sample the same rows and columns") {
    // The short side fits the budget. Only the image must sample it at the stride of the long side.
    PrepareLimits limits;
    caliper_builder::PanelDataLimits page_limits;
    page_limits.max_texture_side = limits.max_texture_side = 3;
    for (auto kind : {blueprint::Primitive::heatmap, blueprint::Primitive::image}) {
        CAPTURE(blueprint::to_string(kind));
        const auto bp = one_panel(kTensor, std::string("primitive = \"") + blueprint::to_string(kind) +
                                          "\"\nbind = { values = \"w\" }");
        const auto input = data({f32("values", "w", {7, 3}, std::vector<float>(21))}, kind);
        const auto native = prep(bp, input, limits);
        REQUIRE(native.state.ready());
        const auto page = caliper_builder::panel_data_result(bp, input, 0, page_limits).at("data");
        const bool image = kind == blueprint::Primitive::image;
        CHECK(page.at(image ? "stride" : "stride_rows") == native.grid.stride_r);
        CHECK(page.at(image ? "stride" : "stride_cols") == native.grid.stride_c);
        CHECK(page.at("values").at("shape").at(0) == native.grid.rows);
        CHECK(page.at("values").at("shape").at(1) == native.grid.cols);
    }
}

TEST_CASE("panel.data and the native plot sample the same point indices") {
    const auto bp = one_panel(kTensor, "primitive = \"points\"\nbind = { positions = \"w\" }");
    const auto input = data({f32("positions", "w", {7, 2}, std::vector<float>(14))}, blueprint::Primitive::points);
    // A partial last interval distinguishes ceiling division from truncation.
    PrepareLimits limits;
    caliper_builder::PanelDataLimits page_limits;
    page_limits.max_points = limits.max_points = 3;
    const auto native = prep(bp, input, limits);
    REQUIRE(native.state.ready());
    const auto page = caliper_builder::panel_data_result(bp, input, 0, page_limits).at("data");
    CHECK(page.at("stride") == native.points.stride);
    CHECK(page.at("x").at("shape").at(0) == native.points.x.size());
}

TEST_CASE("panel.data and the native histogram assign edge values to the same bins") {
    const auto bp = one_panel(kTensor, "primitive = \"histogram\"\nbind = { values = \"w\" }\n"
                                      "options = { bins = 2, range = [0.0, 2.0] }");
    const auto input = data({f32("values", "w", {6}, {-1, 0, 1, 2, 3, NAN})}, blueprint::Primitive::histogram);
    const auto native = prep(bp, input);
    REQUIRE(native.state.ready());
    const auto page = caliper_builder::panel_data_result(bp, input, 0).at("data");
    CHECK(page.at("counts") == native.histogram.counts);
    CHECK(page.at("total") == native.histogram.total);
    CHECK(page.at("outside") == native.histogram.outside);
}

TEST_CASE("prepare: a table shows its columns, figures in one format, and at most max_table_rows rows") {
    const blueprint::Blueprint s = one_panel(kMetrics, "primitive = \"table\"\nbind = { rows = \"m\" }");
    json rows = json::array();
    for (int i = 0; i < 5000; ++i) rows.push_back(json::array({i, 1.0 / (i + 1), "run"}));
    const PreparedPanel p = prep(s, data({table("rows", "m", {{"step", "BIGINT"}, {"loss", "DOUBLE"}, {"name", "VARCHAR"}}, rows)},
                                         blueprint::Primitive::table));
    REQUIRE(p.state.ready());
    CHECK(p.table.columns == std::vector<std::string>{"step", "loss", "name"});
    CHECK(p.table.numeric == std::vector<bool>{true, true, false});
    CHECK(p.table.cells.size() == 1000);
    CHECK(p.table.total_rows == 5000);
    CHECK(p.table.truncated);
    CHECK(p.table.cells[0] == std::vector<std::string>{"0", "1.0000", "run"});
    CHECK(p.table.cells[3][1] == "0.2500");
    CHECK(p.info == "1,000 of 5,000 rows");
    CHECK(has_bound(p, "table cut from 5000 to 1000 rows"));
    CHECK(p.title == "run");
}

TEST_CASE("prepare: a text panel shows its text and the last value") {
    const blueprint::Blueprint s = one_panel(kMetrics, "primitive = \"text\"\nbind = { value = \"m.loss\" }\noptions = { text = \"Loss\" }");
    const PreparedPanel p = prep(s, data({column("value", "m.loss", {0.5, 0.25, nullptr})}, blueprint::Primitive::text));
    REQUIRE(p.state.ready());
    CHECK(p.text.text == "Loss");
    CHECK(p.text.value == "0.25");
    const blueprint::Blueprint t = one_panel("", "primitive = \"text\"\noptions = { text = \"A note.\" }");
    const PreparedPanel q = prep(t, data({}, blueprint::Primitive::text));
    CHECK(q.state.ready());
    CHECK_FALSE(q.text.has_value);
}

TEST_CASE("prepare: states take the panel's place, as short noun phrases naming the source") {
    const blueprint::Blueprint s = parse(R"(caliper_blueprint = 4
[[source]]
id = "gpu"
catalog = "feed:gpu"
[[source]]
id = "w"
catalog = "tensor:w"
[[panel]]
id = "p"
primitive = "table"
bind = { rows = "gpu" }
[[panel]]
id = "h"
primitive = "heatmap"
bind = { values = "w" }
)");
    const PreparedPanel off = prepare_panel(s, s.panels[0], failed("resolve.unavailable", "gpu"));
    CHECK(off.state.kind == PanelStateKind::offline);
    CHECK(off.state.label == "Source offline");
    CHECK(off.state.detail == "feed:gpu");
    CHECK(off.info.empty());

    // Empty data, data that does not fit its slot, and each resolver error.
    const PreparedPanel empty = prepare_panel(s, s.panels[1], data({f32("values", "w", {0, 3}, {})}, blueprint::Primitive::heatmap, "h"));
    CHECK(empty.state.kind == PanelStateKind::empty);
    CHECK(empty.state.label == "No data");
    CHECK(empty.state.detail == "tensor:w");
    const PreparedPanel wrong = prepare_panel(s, s.panels[1], data({f32("values", "w", {4}, {1, 2, 3, 4})}, blueprint::Primitive::heatmap, "h"));
    CHECK(wrong.state.kind == PanelStateKind::mismatch);
    CHECK(wrong.state.label == "Mismatched data");

    for (const char* code : {"resolve.unavailable", "resolve.too_large", "resolve.query_failed", "resolve.timeout",
                             "resolve.unknown_column", "resolve.unknown_source", "resolve.cycle", "panel.not_found",
                             "blueprint.no_open_blueprint", "resolve.not_tabular", "resolve.not_a_tensor", "transform.bad_axis",
                             "loader.io", "resolve.failed", "anything.else"}) {
        const PanelState st = panel_state_for_error(code, "x");
        CHECK(st.kind != PanelStateKind::ready);
        check_noun_phrase(st.label);
    }
    check_noun_phrase(off.state.label);
    check_noun_phrase(empty.state.label);
    check_noun_phrase(wrong.state.label);
}

TEST_CASE("prepare: hostile shapes and values never crash") {
    const blueprint::Blueprint s = one_panel(kTensor, kSeriesPanel);
    // Every value non-finite: no line has a point, which is no data.
    const PreparedPanel p = prep(s, data({f32("y", "w", {3}, {NAN, INFINITY, -INFINITY})}, blueprint::Primitive::series));
    CHECK(p.state.kind == PanelStateKind::empty);
    // A slot that is missing altogether.
    const PreparedPanel q = prep(s, data({}, blueprint::Primitive::series));
    CHECK(q.state.kind == PanelStateKind::empty);
    // A column of strings in a numeric slot draws nothing.
    const blueprint::Blueprint c = one_panel(kMetrics, "primitive = \"histogram\"\nbind = { values = \"m.name\" }");
    const PreparedPanel h = prep(c, data({column("values", "m.name", {"a", "b"})}, blueprint::Primitive::histogram));
    CHECK(h.state.kind == PanelStateKind::empty);
}

TEST_CASE("prepare: a scene panel names its live scene and keeps its options, with no data") {
    namespace cs = caliper_builder::blueprint;
    cs::Blueprint s;
    s.version = blueprint::kFormatVersion;
    cs::Panel p;
    p.id = "world";
    p.primitive = cs::Primitive::scene;
    p.bind["scene"].bindings = {"live:model"};
    p.options.scene.up = "+z";
    p.options.scene.labels = false;
    s.panels.push_back(p);
    caliper_builder::PanelData d;
    d.panel = "world";
    d.primitive = cs::Primitive::scene;
    const PreparedPanel prepared = prepare_panel(s, p, d);
    CHECK(prepared.state.ready());
    CHECK(prepared.scene == "model");
    CHECK(prepared.scene_options.up == std::optional<std::string>("+z"));
    CHECK(prepared.scene_options.labels == std::optional<bool>(false));
    CHECK(prepared.title == "model");
    CHECK(prepared.info == "live:model");
}

TEST_CASE("prepare: a new raw source sequence starts at one and each draw gets a fresh serial") {
    RawSourceSerials serials;
    CHECK(serials.next() == 1);
    CHECK(serials.next() == 2);
    CHECK(RawSourceSerials{}.next() == 1);

    const auto bp = one_panel(kTensor, R"(primitive = "ui"
bind = { value = "w" })");
    const auto input = data({f32("value", "w", {2}, {1, 2})}, blueprint::Primitive::ui);
    const auto first = prep(bp, input);
    const auto second = prep(bp, input);
    CHECK(first.ui.raw_sources.at("value").serial > 0);
    CHECK(second.ui.raw_sources.at("value").serial > first.ui.raw_sources.at("value").serial);
}

TEST_CASE("prepare: the Luau raw tensor fallback gives the name from the session loader") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"(
        return { draw = function(ctx: UiContext)
            local tensor = sources.tensor("sample")
            local props = assert(ctx.props)
            assert(tensor ~= nil and tensor.dtype == props.expected, "raw tensor type mismatch")
        end }
    )"));
    caliper_ui::test::Backend backend;
    for (auto type : {DType::u8, DType::i8, DType::u16, DType::i16, DType::u32, DType::i32, DType::u64,
                      DType::i64, DType::f16, DType::f32, DType::f64, DType::boolean}) {
        const std::string name = caliper_builder::dtype_name(type);
        CAPTURE(name);
        DType decoded;
        REQUIRE(caliper_builder::dtype_from_name(name, &decoded));
        REQUIRE(decoded == type);
        caliper_ui::UiFrameInput input;
        input.props = {{"expected", name}};
        auto& raw = input.raw_sources["sample"];
        const std::uint8_t bytes[sizeof(double)]{};
        raw.data = bytes;
        raw.shape = {1};
        raw.byte_len = caliper_builder::dtype_size(type);
        raw.dtype = map_builder_dtype(decoded);
        const auto result = vm.frame(input, backend);
        CHECK_MESSAGE(result.error.ok(), result.error.message);
    }
}

TEST_CASE("prepare: scalar history snapshots remain readable as UI series") {
    const auto bp = one_panel(kTensor, "primitive = \"ui\"\nbind = { value = \"w\" }");
    auto slot = f32("value", "w", {}, {0.25f});
    slot.snapshot_step = 88;
    const auto prepared = prep(bp, data({slot}, blueprint::Primitive::ui));
    REQUIRE(prepared.ui.series.count("value") == 1);
    CHECK(prepared.ui.series.at("value").x == std::vector<double>{88});
    CHECK(prepared.ui.series.at("value").y == std::vector<double>{0.25});
    CHECK(prepared.ui.tensors.at("value").shape.empty());
}

TEST_CASE("prepare: a UI tensor above the frame maximum has only raw data") {
    const blueprint::Panel panel{"p", blueprint::Primitive::ui};
    const auto limit = caliper_ui::limits::kTensorValuesMax;
    auto prepare = [&](std::size_t count) {
        auto slot = tensor<std::uint8_t>("scores", "w", DType::u8, {static_cast<std::int64_t>(count)},
                                         std::vector<std::uint8_t>(count));
        slot.generation = 0;
        return prepare_panel({}, panel, data({slot}, panel.primitive));
    };
    const auto full = prepare(limit);
    REQUIRE(full.ui.tensors.count("scores") == 1);
    CHECK(full.ui.tensors.at("scores").generation == 0);
    CHECK(full.ui.tensors.at("scores").values.size() == limit);
    CHECK_FALSE(full.ui.tensors.at("scores").truncated);

    const auto large = prepare(limit + 1);
    CHECK(large.ui.tensors.count("scores") == 0);
    REQUIRE(large.ui.raw_sources.count("scores") == 1);
    CHECK(large.ui.raw_sources.at("scores").tensor.numel() == limit + 1);
}

TEST_CASE("a histogram without an axis label uses the stock example label") {
    const auto kind = blueprint::Primitive::histogram;
    const auto bp = one_panel(kTensor, kHistogramPanel);
    const auto native = prep(bp, data({f32("values", "w", {2}, {1, 2})}, kind));
    const auto example = stock_axes(kind, nullptr);
    REQUIRE(example.axes);
    CHECK(example.axes->y_label == native.y_label);
}
