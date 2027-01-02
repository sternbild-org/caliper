// Numeric plots use the same input and axis rules for series and histograms.
#include "runtime/live/live_plots.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_chrome.h"
#include "runtime/live/live_panel_gesture.h"
#include "runtime/live/live_panel_store.h"

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace caliper_live_views {

namespace {

constexpr size_t   kSeriesRawMax = 8192;

// A bare view on a page (the browser element's plate): its plots' ticks in
// the element's 10.5 px mono, as the TypeScript views draw them. Returns
// whether a font was pushed (pop it after the plot).
bool push_page_ticks(const CaliperCore* core, const CaliperLiveViewsState* S) {
    if (!core->views_bare || !S->events) return false;
    ImFont* f = mono_face();
    if (!f) return false;
    ImGui::PushFont(f, 10.5f * kMonoEm);
    return true;
}

// The axis flags of a plot: fit while following, never fit y on a log scale
// (setup_zoom does), and locked while a selection is dragged.
void plot_flags(const CaliperLiveViewsState* S, const View& v, ImPlotAxisFlags* xf, ImPlotAxisFlags* yf) {
    (void)S;
    const Gesture& g = v.gesture.state();
    const ImPlotAxisFlags lock = g.down && g.selecting ? ImPlotAxisFlags_Lock : 0;
    const ImPlotAxisFlags fit = v.follow ? ImPlotAxisFlags_AutoFit : 0;
    *xf = fit | lock;
    *yf = (v.log_y ? 0 : fit) | lock;
}

// A band over the plot's whole height from x = a to x = b (plot units).
void plot_band(double a, double b, bool fill) {
    const ImPlotRect lim = ImPlot::GetPlotLimits();
    ImVec2 p = ImPlot::PlotToPixels(std::min(a, b), lim.Y.Max), q = ImPlot::PlotToPixels(std::max(a, b), lim.Y.Min);
    if (q.x - p.x < 1.0f) q.x = p.x + 1.0f;
    ImPlot::PushPlotClipRect();
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    if (fill) dl->AddRectFilled(p, q, kSelFill);
    dl->AddRect(p, q, kSelLine, 0.0f, 0, 1.0f);
    ImPlot::PopPlotClipRect();
}

void plot_geometry(View& v) {
    const ImVec2 pp = ImPlot::GetPlotPos(), ps = ImPlot::GetPlotSize();
    const ImPlotRect lim = ImPlot::GetPlotLimits();
    v.report(pp, ps, {lim.X.Min, lim.X.Max, lim.Y.Min, lim.Y.Max});
}

std::string step_detail(const View& v, int64_t step) {
    Detail d;
    d.integer("step", step);
    const int64_t i = step - (int64_t)v.numeric.start();
    if (i >= 0 && (size_t)i < v.numeric.samples().size() && std::isfinite(v.numeric.samples()[(size_t)i])) d.num("value", v.numeric.samples()[(size_t)i]);
    return d.str();
}

// ---- histogram -------------------------------------------------------------
std::string bin_detail(const View& v, int64_t b) {
    const double lo = v.numeric.low(), w = ((double)v.numeric.high() - lo) / (double)std::max<size_t>(1, v.numeric.samples().size());
    return Detail().integer("bin", b).num("lo", lo + (double)b * w).num("hi", lo + (double)(b + 1) * w)
        .num("count", (double)v.numeric.samples()[(size_t)b]).str();
}

}  // namespace

void Plots::clear_plot_buffers() {
    xs.clear();
    ys.clear();
}

void Plots::request_plot_draw() {
    draw_dirty = true;
}

void Plots::set_follow(bool on) {
    follow = on;
}

void Plots::set_log(bool on) {
    log_y = on;
    fit_once = true;   // Fit the new scale once, as the browser does.
}

void Plots::change_follow(const EventSink& sink, const std::string& name, bool on) {
    if (follow == on) return;
    set_follow(on);
    emit(sink, name, "toggle", Detail().text("name", "follow").flag("on", on).str());
}

void Plots::toggle_follow(const EventSink& sink, const std::string& name) {
    change_follow(sink, name, !follow);
    if (follow) fit_once = true;
}

void Plots::toggle_log(const EventSink& sink, const std::string& name) {
    set_log(!log_y);
    emit(sink, name, "toggle", Detail().text("name", "log").flag("on", log_y).str());
}

void Plots::reset_plot(const EventSink& sink, const std::string& name) {
    change_follow(sink, name, true);
    if (log_y) {
        log_y = false;
        emit(sink, name, "toggle", Detail().text("name", "log").flag("on", false).str());
    }
    fit_once = true;
    pan_pending = false;
    zoom_limits = false;
    if (sel_s1 != sel_s0) emit(sink, name, "select", "{}");
    sel_s0 = sel_s1 = 0;
    request_plot_draw();
}

// ---- series ----------------------------------------------------------------
// Min/max envelope of the series into ~2*buckets points (index order), so a
// long ring draws in bounded time and keeps its spikes.
void Plots::decimate_series(View& v, size_t buckets) {
    v.clear_plot_buffers();
    const size_t n = v.numeric.samples().size();
    const size_t per = (n + buckets - 1) / buckets;
    for (size_t b0 = 0; b0 < n; b0 += per) {
        const size_t b1 = std::min(n, b0 + per);
        size_t imin = b0, imax = b0;
        for (size_t i = b0; i < b1; ++i) {
            if (v.numeric.samples()[i] < v.numeric.samples()[imin]) imin = i;
            if (v.numeric.samples()[i] > v.numeric.samples()[imax]) imax = i;
        }
        const size_t a = std::min(imin, imax), b = std::max(imin, imax);
        v.xs.push_back((double)(v.numeric.start() + a));
        v.ys.push_back(v.numeric.samples()[a]);
        if (b != a) {
            v.xs.push_back((double)(v.numeric.start() + b));
            v.ys.push_back(v.numeric.samples()[b]);
        }
    }
}

// Before BeginPlot: stop following on a pan or a wheel over last frame's
// plot, so that the pan or zoom shows this frame; fit once if asked. The
// wheel zooms about the pointer by the browser element's factor (ImPlot's own
// wheel zoom, a fixed step per event, is off meanwhile).
void Plots::before_plot(CaliperLiveViewsState* S, View& v) {
    const Gesture& g = v.gesture.state();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 m = io.MousePos;
    const float* a = v.geo_area;
    const bool over = v.geo_valid && m.x >= a[0] && m.y >= a[1] && m.x < a[0] + a[2] && m.y < a[1] + a[3];
    if (v.follow && ((g.down && !g.selecting && g.moved) || (over && io.MouseWheel != 0.0f)))
        v.change_follow(S->events, v.name, false);
    v.zoom_limits = false;
    if (v.pan_pending && a[2] > 0.0f && a[3] > 0.0f) {
        // The drag that stopped following moved the pointer while the axes
        // still fitted the data: pan by all of it now.
        const double* w = v.geo_window;
        const double dx = v.pan_dx / a[2] * (w[1] - w[0]);
        auto ty = [&](double y) { return v.log_y ? std::log10(std::max(y, 1e-300)) : y; };
        auto uy = [&](double t) { return v.log_y ? std::pow(10.0, t) : t; };
        const double y0 = ty(w[2]), y1 = ty(w[3]), dy = v.pan_dy / a[3] * (y1 - y0);
        v.zoom_lim[0] = w[0] - dx;
        v.zoom_lim[1] = w[1] - dx;
        v.zoom_lim[2] = uy(y0 + dy);
        v.zoom_lim[3] = uy(y1 + dy);
        v.zoom_limits = true;
    }
    v.pan_pending = false;
    if (over && io.MouseWheel != 0.0f && a[2] > 0.0f && a[3] > 0.0f) {
        const double f = std::exp(0.15 * (double)io.MouseWheel);
        const double* w = v.geo_window;
        const double cx = w[0] + (m.x - a[0]) / a[2] * (w[1] - w[0]);
        auto ty = [&](double y) { return v.log_y ? std::log10(std::max(y, 1e-300)) : y; };
        auto uy = [&](double t) { return v.log_y ? std::pow(10.0, t) : t; };
        const double y0 = ty(w[2]), y1 = ty(w[3]);
        const double cy = y1 - (m.y - a[1]) / a[3] * (y1 - y0);
        v.zoom_lim[0] = cx + (w[0] - cx) / f;
        v.zoom_lim[1] = cx + (w[1] - cx) / f;
        v.zoom_lim[2] = uy(cy + (y0 - cy) / f);
        v.zoom_lim[3] = uy(cy + (y1 - cy) / f);
        v.zoom_limits = true;
    }
    v.zoom_rate_saved = ImPlot::GetInputMap().ZoomRate;
    ImPlot::GetInputMap().ZoomRate = 0.0f;
    // A log y axis is fitted here, to the positive values only (ImPlot's fit
    // would reach down to a zero value); x is ImPlot's.
    v.log_fit_now = v.log_y && (v.follow || v.fit_once);
    if (v.fit_once) {
        if (v.log_y) ImPlot::SetNextAxisToFit(ImAxis_X1);
        else ImPlot::SetNextAxesToFit();
        v.fit_once = false;
    }
}

// After SetupAxes: this frame's wheel zoom, or the fit of a log y axis to
// the positive values with 5% of their decades as padding (the browser views').
void Plots::setup_zoom(const View& v) {
    if (v.zoom_limits) {
        ImPlot::SetupAxesLimits(v.zoom_lim[0], v.zoom_lim[1], v.zoom_lim[2], v.zoom_lim[3], ImPlotCond_Always);
    } else if (v.log_fit_now) {
        double lo = INFINITY, hi = -INFINITY;
        for (float x : v.numeric.samples())
            if (std::isfinite(x) && x > 0.0f) { lo = std::min(lo, (double)x); hi = std::max(hi, (double)x); }
        if (!(hi >= lo)) { lo = 0.1; hi = 10.0; }
        const double l = std::log10(lo), h = std::log10(hi), pad = std::max(0.05, (h - l) * 0.05);
        ImPlot::SetupAxisLimits(ImAxis_Y1, std::pow(10.0, l - pad), std::pow(10.0, h + pad), ImPlotCond_Always);
    }
}

// Inside the plot, after its items: a double click follows again.
void Plots::after_plot(CaliperLiveViewsState* S, View& v) {
    if (ImPlot::IsPlotHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) v.change_follow(S->events, v.name, true);
}

// After the plot, drawn or not: ImPlot's own wheel zoom back as it was.
void Plots::end_plot_input() {
    ImPlot::GetInputMap().ZoomRate = zoom_rate_saved;
}

// The gesture of a plot (series, histogram) while the host listens for
// events: a left press inside the plot starts it, the drag follows the mouse
// in plot x, the release ends it. ImPlot keeps its own pan, zoom and fit; the
// axes are locked while a selection is dragged so they stay put.
bool Plots::plot_gesture(CaliperLiveViewsState* S, View& v, double mx) {
    if (!v.gesture.track_plot(mx)) return false;
    const Gesture& g = v.gesture.state();
    if (v.follow && !g.selecting && g.moved) {
        // A pan stops following. ImPlot pans from the next frame on; the
        // movement so far is applied then (pan_pending).
        v.change_follow(S->events, v.name, false);
        v.pan_pending = true;
        const ImGuiIO& io = ImGui::GetIO();
        v.pan_dx = io.MousePos.x - g.x0;
        v.pan_dy = io.MousePos.y - g.y0;
    }
    return v.gesture.release_plot();
}

void Plots::draw_series(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    const bool open = begin_window(core, v, ImVec2(360.0f, 200.0f));
    if (!open) { ImGui::End(); return; }
    const size_t n = v.numeric.samples().size();
    draw_header(core, S, v, kToolPause | kToolLog | kToolFollow);
    under_header(core, S, v);
    {
        char tel[160], line[260];
        telemetry(tel, sizeof tel, S, v);
        if (n)
            std::snprintf(line, sizeof line, "series n=%zu  latest %.6g @ step %llu  %s", n, v.numeric.samples().back(),
                          (unsigned long long)(v.numeric.start() + n - 1), tel);
        else
            std::snprintf(line, sizeof line, "series (no values yet)  %s", tel);
        debug_line(core, line);
    }
    const bool ev = true;   // gestures everywhere; events only through a sink
    const Gesture& g = v.gesture.state();
    before_plot(S, v);
    ImPlotAxisFlags xf, yf;
    plot_flags(S, v, &xf, &yf);
    const bool page_ticks = push_page_ticks(core, S);
    if (ImPlot::BeginPlot("##caliper.series", ImVec2(-1, -1), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes("step", nullptr, xf, yf);
        if (v.log_y) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        setup_zoom(v);
        // The retained steps [lo, hi), as the browser view bounds a selection.
        const int64_t lo = (int64_t)v.numeric.start(), hi = (int64_t)(v.numeric.start() + n);
        if (n) {
            ImPlotSpec line;
            if (S->look.plot) line.LineColor = ImGui::ColorConvertU32ToFloat4(S->look.plot);
            if (n <= kSeriesRawMax) {
                ImPlot::PlotLine("##line", v.numeric.samples().data(), (int)n, 1.0, (double)v.numeric.start(), line);
            } else {
                if (v.draw_dirty) decimate_series(v, 2048);
                ImPlot::PlotLine("##line", v.xs.data(), v.ys.data(), (int)v.xs.size(), line);
            }
            v.draw_dirty = false;
            if (ImPlot::IsPlotHovered() && !(ev && g.down)) {
                const ImPlotPoint mp = ImPlot::GetPlotMousePos();
                const double rel = std::round(mp.x - (double)v.numeric.start());
                const size_t i = (size_t)std::clamp(rel, 0.0, (double)(n - 1));
                const double x = (double)(v.numeric.start() + i), y = v.numeric.samples()[i];
                ImPlotSpec spec;
                spec.Marker = ImPlotMarker_Circle;
                spec.MarkerSize = 4.0f;
                ImPlot::PlotScatter("##hover", &x, &y, 1, spec);
                ImGui::SetTooltip("step %llu\nvalue %.6g", (unsigned long long)(v.numeric.start() + i),
                                  (double)v.numeric.samples()[i]);
                v.panel_events.set_hover_item((int64_t)(v.numeric.start() + i));
                if (ev) {
                    const int64_t step = (int64_t)(v.numeric.start() + i);
                    v.panel_events.emit_hover(S->events, v.name, step, [&] { return step_detail(v, step); });
                }
            } else {
                v.panel_events.set_hover_item(-1);
                if (ev && !g.down) v.panel_events.leave();
            }
        }
        if (ev) {
            const double mx = ImPlot::GetPlotMousePos().x;
            if (plot_gesture(S, v, mx)) {
                const bool had = v.sel_s1 > v.sel_s0;
                if (g.selecting && g.moved) {
                    const int64_t s0 = std::max(lo, (int64_t)std::ceil(std::min(g.d0x, g.d1x)));
                    const int64_t s1 = std::min(hi, (int64_t)std::floor(std::max(g.d0x, g.d1x)) + 1);
                    if (s1 > s0) {
                        v.sel_s0 = s0;
                        v.sel_s1 = s1;
                        emit(S->events, v.name, "select", Detail().ipair("steps", s0, s1).str());
                    } else if (had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                } else if (!g.moved) {
                    if (g.selecting && had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                    if (hi > lo) {
                        const int64_t step = std::clamp((int64_t)std::llround(mx), lo, hi - 1);
                        emit(S->events, v.name, "pick", step_detail(v, step));
                    }
                }
                v.gesture.end_selection();
            }
            if (v.sel_s1 > v.sel_s0) plot_band((double)v.sel_s0, (double)(v.sel_s1 - 1), true);
            if (g.down && g.selecting && g.moved) plot_band(g.d0x, g.d1x, false);
            // A linked selection: markers at the selected steps that are held
            // (at most 4096, the first ones).
            if (v.link.axis() == 4 && n) {
                std::vector<double> mx, my;
                for (int64_t step : v.link.items()) {
                    if (step < lo || step >= hi) continue;
                    const float y = v.numeric.samples()[(size_t)(step - lo)];
                    if (!std::isfinite(y)) continue;
                    mx.push_back((double)step);
                    my.push_back(y);
                    if (mx.size() >= 4096) break;
                }
                if (!mx.empty()) {
                    ImPlotSpec spec;
                    spec.Marker = ImPlotMarker_Circle;
                    spec.MarkerSize = 3.5f;
                    spec.MarkerFillColor = ImGui::ColorConvertU32ToFloat4(kSelLine);
                    spec.MarkerLineColor = ImGui::ColorConvertU32ToFloat4(kSelLine);
                    ImPlot::PlotScatter("##linked", mx.data(), my.data(), (int)mx.size(), spec);
                }
            }
        }
        after_plot(S, v);
        plot_geometry(v);
        ImPlot::EndPlot();
    }
    if (page_ticks) ImGui::PopFont();
    v.end_plot_input();
    ImGui::End();
}

void Plots::draw_histogram(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    const bool open = begin_window(core, v, ImVec2(360.0f, 200.0f));
    if (!open) { ImGui::End(); return; }
    const size_t B = v.numeric.samples().size();
    draw_header(core, S, v, kToolPause | kToolLog);
    under_header(core, S, v);
    {
        char tel[160], line[220];
        telemetry(tel, sizeof tel, S, v);
        std::snprintf(line, sizeof line, "histogram bins=%zu [%.4g, %.4g]  %s", B, v.numeric.low(), v.numeric.high(), tel);
        debug_line(core, line);
    }
    const bool ev = true;   // gestures everywhere; events only through a sink
    const Gesture& g = v.gesture.state();
    before_plot(S, v);
    ImPlotAxisFlags xf, yf;
    plot_flags(S, v, &xf, &yf);
    const bool page_ticks = push_page_ticks(core, S);
    if (ImPlot::BeginPlot("##caliper.histogram", ImVec2(-1, -1), ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes(nullptr, kHistogramYLabel, xf, yf);
        if (v.log_y) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        setup_zoom(v);
        const double w = B ? ((double)v.numeric.high() - (double)v.numeric.low()) / (double)B : 1.0;
        if (B) {
            if (v.draw_dirty || v.xs.size() != B) {
                v.xs.resize(B);
                v.ys.resize(B);
                for (size_t i = 0; i < B; ++i) {
                    v.xs[i] = (double)v.numeric.low() + ((double)i + 0.5) * w;
                    v.ys[i] = v.numeric.samples()[i];
                }
                v.draw_dirty = false;
            }
            ImPlotSpec bars;
            if (S->look.plot) bars.FillColor = bars.LineColor = ImGui::ColorConvertU32ToFloat4(S->look.plot);
            ImPlot::PlotBars("##bars", v.xs.data(), v.ys.data(), (int)B, w, bars);
            bool over = false;
            if (ImPlot::IsPlotHovered() && !(ev && g.down)) {
                const ImPlotPoint mp = ImPlot::GetPlotMousePos();
                const double fi = std::floor((mp.x - (double)v.numeric.low()) / w);
                if (fi >= 0.0 && fi < (double)B) {
                    const size_t i = (size_t)fi;
                    over = true;
                    v.panel_events.set_hover_item((int64_t)i);
                    ImGui::SetTooltip("[%.6g, %.6g)\ncount %.6g", (double)v.numeric.low() + (double)i * w,
                                      (double)v.numeric.low() + (double)(i + 1) * w, (double)v.numeric.samples()[i]);
                    if (ev)
                        v.panel_events.emit_hover(S->events, v.name, (int64_t)i,
                                                  [&] { return bin_detail(v, (int64_t)i); });
                }
            }
            if (!over) v.panel_events.set_hover_item(-1);
            if (ev && !over && !g.down) v.panel_events.leave();
        }
        if (ev && B) {
            const double mx = ImPlot::GetPlotMousePos().x;
            if (plot_gesture(S, v, mx)) {
                const bool had = v.sel_s1 > v.sel_s0;
                if (g.selecting && g.moved) {
                    const int64_t b0 = std::max<int64_t>(0, (int64_t)std::floor((std::min(g.d0x, g.d1x) - v.numeric.low()) / w));
                    const int64_t b1 = std::min<int64_t>((int64_t)B, (int64_t)std::ceil((std::max(g.d0x, g.d1x) - v.numeric.low()) / w));
                    if (b1 > b0) {
                        v.sel_s0 = b0;
                        v.sel_s1 = b1;
                        emit(S->events, v.name, "select",
                             Detail().pair("range", v.numeric.low() + (double)b0 * w, v.numeric.low() + (double)b1 * w).str());
                    } else if (had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                } else if (!g.moved) {
                    if (g.selecting && had) {
                        v.sel_s0 = v.sel_s1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                    const double fi = std::floor((mx - (double)v.numeric.low()) / w);
                    if (fi >= 0.0 && fi < (double)B) emit(S->events, v.name, "pick", bin_detail(v, (int64_t)fi));
                }
                v.gesture.end_selection();
            }
            if (v.sel_s1 > v.sel_s0) {
                if (v.sel_s1 > (int64_t)B) v.sel_s0 = v.sel_s1 = 0;   // fewer bins now
                else plot_band(v.numeric.low() + (double)v.sel_s0 * w, v.numeric.low() + (double)v.sel_s1 * w, true);
            }
            if (g.down && g.selecting && g.moved) plot_band(g.d0x, g.d1x, false);
        }
        after_plot(S, v);
        plot_geometry(v);
        ImPlot::EndPlot();
    }
    if (page_ticks) ImGui::PopFont();
    v.end_plot_input();
    ImGui::End();
}

}  // namespace caliper_live_views
