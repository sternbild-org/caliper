// A source can have a different number of samples on each axis.
#include "runtime/interface_engine/ui_plot_library.h"

#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_point_source.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <string>

TEST_CASE("plot.line sends only complete coordinate pairs from a series") {
    struct Plot : caliper_ui::test::Backend {
        caliper_ui::UiSeriesData points;
        bool plot_begin(std::string_view, const caliper_ui::UiPlotOptions&) override { return true; }
        void plot_line(std::string_view, const double* x, const double* y, std::size_t count) override {
            points.x.assign(x, x + count);
            points.y.assign(y, y + count);
        }
    } backend;

    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    plot.line("Counts", "samples")
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.series["samples"] = {{3, 7, 12}, {1, 4}};
    REQUIRE(vm.frame(input, backend).ok());
    CHECK(backend.points.x == std::vector<double>{3, 7});
    CHECK(backend.points.y == input.series.at("samples").y);
}

namespace {

using namespace caliper_ui;

struct ScatterPlot : test::Backend {
    std::optional<UiPlotSourcePoints> request;
    bool began = false;
    bool three_d = false;

    bool plot_begin(std::string_view, const UiPlotOptions&) override { began = true; return true; }
    void plot_scatter_source(std::string_view, const UiPlotSourcePoints& value) override { request = value; }
    void plot_scatter3d_source(std::string_view, const UiPlotSourcePoints& value, const UiPlot3DOptions&) override {
        three_d = true;
        request = value;
    }
};

// Distinct values expose a fallback to the default coordinates or uniform markers.
constexpr std::uint32_t samples[][5] = {{3, 7, 12, 2, 0x12345678}, {5, 9, 14, 4, 0x87654321}};

UiFrameResult draw_scatter(ScatterPlot& backend, bool three_d, const std::string& options) {
    UiFrameInput input;
    auto& source = input.raw_sources["samples"];
    source.shape = {std::size(samples), std::size(samples[0])};
    source.column_names = {"height", "depth", "width", "scale", "tint"};
    source.dtype = UiRawDType::u32;
    source.data = reinterpret_cast<const std::uint8_t*>(samples);
    source.byte_len = sizeof(samples);

    UiVm vm;
    const std::string fn = three_d ? "plot.scatter3d" : "plot.scatter";
    REQUIRE(vm.load("return { draw = function(_ctx: UiContext): () " + fn +
                    "(\"Counts\", \"samples\", {" + options + "}) end }"));
    return vm.frame(input, backend);
}

TEST_CASE("plot.scatter accepts only whole source column indices for native markers") {
    const auto beyond_index = std::to_string(std::numeric_limits<int>::max() + 1LL);
    for (bool three_d : {false, true}) {
        auto refuse = [&](const std::string& key, const std::string& value) {
            INFO(three_d, " ", key, " = ", value);
            ScatterPlot plot;
            const auto result = draw_scatter(plot, three_d, key + " = " + value + ", size = 3");
            CHECK_FALSE(result.ok());
            CHECK(result.error.message.find("'" + key + "' column index must be an integer") != std::string::npos);
            CHECK_FALSE(plot.began);
            CHECK_FALSE(plot.request.has_value());
        };
        for (const char* key : {"x", "y", "size_col", "color_col"})
            refuse(key, "1.5");
        if (three_d)
            refuse("z", "1.5");
        for (const char* value : {"0", "-1", "math.huge", "0/0"})
            refuse("x", value);
        refuse("x", beyond_index);

        ScatterPlot plot;
        REQUIRE(draw_scatter(plot, three_d, "x = 3, size = 3").ok());
        REQUIRE(plot.request.has_value());
        CHECK(plot.request->x.index_1based == 3);
        CHECK(plot.request->size == 3);
    }
}

TEST_CASE("native scatter uses the same coordinates and markers for column names and indices") {
    for (bool three_d : {false, true}) {
        for (bool named : {false, true}) {
            INFO(three_d, " ", named);
            std::string options = named ? R"(x = "width", y = "height", size_col = "scale", color_col = "tint")"
                                        : "x = 3, y = 1, size_col = 4, color_col = 5";
            if (three_d)
                options += named ? R"(, z = "depth")" : ", z = 2";
            ScatterPlot plot;
            REQUIRE(draw_scatter(plot, three_d, options).ok());
            REQUIRE(plot.request.has_value());
            CHECK(plot.three_d == three_d);
            if (named)
                CHECK(plot.request->x.name == "width");

            std::size_t count = 0;
            source_points(*plot.request, three_d, 0, [&](double x, double y, double z, std::uint32_t color, float scale) {
                REQUIRE(count < std::size(samples));
                const auto& row = samples[count++];
                CHECK(x == row[2]);
                CHECK(y == row[0]);
                CHECK(z == (three_d ? row[1] : 0));
                CHECK(color == row[4]);
                CHECK(scale == row[3]);
            });
            CHECK(count == std::size(samples));
        }
    }
}

TEST_CASE("native scatter accepts UiColumnRef indices above the source table limit") {
    const auto column = std::to_string(limits::kTableColumnsMax + 1);
    ScatterPlot table;
    const auto result = draw_scatter(table, false, "x = " + column);
    CHECK_FALSE(result.ok());
    CHECK(result.error.message.find("'x' column index must be an integer in 1.." +
                                    std::to_string(limits::kTableColumnsMax)) != std::string::npos);
    for (bool three_d : {false, true}) {
        ScatterPlot plot;
        const int last = std::numeric_limits<int>::max();
        REQUIRE(draw_scatter(plot, three_d, "size = 3, x = " + std::to_string(last)).ok());
        REQUIRE(plot.request.has_value());
        CHECK(plot.request->x.index_1based == last);
    }
}

}  // namespace
