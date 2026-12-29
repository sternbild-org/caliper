// A source can have a different number of samples on each axis.
#include "runtime/interface_engine/ui_plot_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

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
