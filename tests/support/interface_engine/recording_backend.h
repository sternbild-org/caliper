// Records the calls of a piece without a window. A test overrides the calls that it answers or counts.
#pragma once

#include "runtime/interface_engine/ui_backend.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui::test {

struct RecordedCall {
    std::string kind;
    std::string label;
    bool muted = false;
    bool mono = false;
    double value = 0.0;
    bool bool_value = false;
    std::vector<double> xs;
    std::vector<double> ys;
    caliper_ui::UiPlotOptions plot_opts;
};

class RecordingBackend : public caliper_ui::UiBackend {
public:
    bool next_button_click = false;
    bool next_slider_changed = false;
    double next_slider_value = 0.0;
    bool next_checkbox_changed = false;
    bool next_checkbox_value = false;

    std::vector<RecordedCall> calls;

    void text(std::string_view content, bool muted, bool mono) override {
        RecordedCall c;
        c.kind = "text";
        c.label = std::string(content);
        c.muted = muted;
        c.mono = mono;
        calls.push_back(std::move(c));
    }

    bool button(std::string_view label, float width, float height) override {
        RecordedCall c;
        c.kind = "button";
        c.label = std::string(label);
        c.xs = {width, height};
        calls.push_back(std::move(c));
        return next_button_click;
    }

    std::pair<double, bool> slider(
        std::string_view label,
        double value,
        double min_v,
        double max_v) override {
        RecordedCall c;
        c.kind = "slider";
        c.label = std::string(label);
        c.value = value;
        c.xs = {min_v, max_v};
        calls.push_back(std::move(c));
        if (next_slider_changed)
            return {next_slider_value, true};
        return {value, false};
    }

    std::pair<bool, bool> checkbox(std::string_view label, bool value) override {
        RecordedCall c;
        c.kind = "checkbox";
        c.label = std::string(label);
        c.bool_value = value;
        calls.push_back(std::move(c));
        if (next_checkbox_changed)
            return {next_checkbox_value, true};
        return {value, false};
    }

    bool plot_begin(std::string_view title, const caliper_ui::UiPlotOptions& opts) override {
        RecordedCall c;
        c.kind = "plot_begin";
        c.label = std::string(title);
        c.plot_opts = opts;
        calls.push_back(std::move(c));
        return true;
    }

    void plot_line(
        std::string_view label,
        const double* xs,
        const double* ys,
        std::size_t count) override {
        RecordedCall c;
        c.kind = "plot_line";
        c.label = std::string(label);
        if (xs && count > 0)
            c.xs.assign(xs, xs + count);
        if (ys && count > 0)
            c.ys.assign(ys, ys + count);
        calls.push_back(std::move(c));
    }

    void plot_finish() override {
        RecordedCall c;
        c.kind = "plot_finish";
        calls.push_back(std::move(c));
    }
};

}  // namespace caliper_ui::test
