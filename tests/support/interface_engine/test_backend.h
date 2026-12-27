// This backend accepts a piece without a window or an input event.
// Each test owns its backend on the thread that runs the piece.
#pragma once

#include "runtime/interface_engine/ui_backend.h"

#include <cstddef>
#include <string_view>
#include <utility>

namespace caliper_ui::test {

class Backend : public UiBackend {
public:
    void text(std::string_view, bool, bool) override {}
    bool button(std::string_view, float, float) override { return false; }
    std::pair<double, bool> slider(std::string_view, double value, double, double) override {
        return {value, false};
    }
    std::pair<bool, bool> checkbox(std::string_view, bool value) override { return {value, false}; }
    bool plot_begin(std::string_view, const UiPlotOptions&) override { return false; }
    void plot_line(std::string_view, const double*, const double*, std::size_t) override {}
    void plot_finish() override {}
};

}  // namespace caliper_ui::test
