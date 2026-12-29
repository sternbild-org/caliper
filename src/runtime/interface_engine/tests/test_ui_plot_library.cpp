// A source can have a different number of samples on each axis.
#include "runtime/interface_engine/ui_plot_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <optional>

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

TEST_CASE("plot.scatter accepts only whole source column indices for native markers") {
    using namespace caliper_ui;
    struct Plot : test::Backend {
        std::optional<UiPlotSourcePoints> request;
        bool plot_begin(std::string_view, const UiPlotOptions&) override { return true; }
        void plot_scatter_source(std::string_view, const UiPlotSourcePoints& value) override { request = value; }
    } backend;

    const float values[] = {3, 7, 12};
    UiFrameInput input;
    auto& source = input.raw_sources["samples"];
    source.shape = {1, 3};
    source.dtype = UiRawDType::f32;
    source.data = reinterpret_cast<const std::uint8_t*>(values);
    source.byte_len = sizeof(values);

    UiVm vm;
    SUBCASE("a fractional column produces an error before the plot receives points") {
        REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    plot.scatter("Counts", "samples", { x = 1.5, size = 3 })
end }
)luau"));
        const auto result = vm.frame(input, backend);
        CHECK_FALSE(result.ok());
        CHECK(result.error.message.find("'x' column index must be an integer") != std::string::npos);
        CHECK_FALSE(backend.request.has_value());
    }
    SUBCASE("the one-based index selects the third column") {
        REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    plot.scatter("Counts", "samples", { x = 3, size = 3 })
end }
)luau"));
        REQUIRE(vm.frame(input, backend).ok());
        REQUIRE(backend.request.has_value());
        CHECK(backend.request->x.index_1based == 3);
    }
}
