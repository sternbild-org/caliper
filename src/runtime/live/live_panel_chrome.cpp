// The header and the geometry report use the same window as the panel data.
#include "runtime/live/live_panel_chrome.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_events.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace caliper_live_views {
namespace {

// ---- the header ---------------------------------------------------------------------
// What a view's header says about it, as the browser element's header does
// (sdk/js/views/info.ts): 4 significant digits, an exponent below 1e-3 or
// from 1e5.
std::string fmt4(double v) {
    if (!std::isfinite(v)) return std::isnan(v) ? "NaN" : v > 0 ? "inf" : "-inf";
    if (v == 0.0) return "0";
    char b[48];
    const double a = std::fabs(v);
    if (a >= 1e5 || a < 1e-3) {
        std::snprintf(b, sizeof b, "%.3e", v);
        // "1.234e-04" as JavaScript writes it: "1.234e-4"
        std::string t = b;
        const size_t e = t.find('e');
        std::string mant = t.substr(0, e), ex = t.substr(e + 1);
        const bool neg = !ex.empty() && ex[0] == '-';
        if (!ex.empty() && (ex[0] == '-' || ex[0] == '+')) ex.erase(0, 1);
        while (ex.size() > 1 && ex[0] == '0') ex.erase(0, 1);
        if (mant.find('.') != std::string::npos) {
            while (mant.back() == '0') mant.pop_back();
            if (mant.back() == '.') mant.pop_back();
        }
        return mant + "e" + (neg ? "-" : "") + ex;
    }
    std::snprintf(b, sizeof b, "%.4g", v);
    std::snprintf(b, sizeof b, "%.10g", std::strtod(b, nullptr));   // 1.235e+04 -> 12350
    return b;
}

const char* const kTimes = "\xC3\x97";      // U+00D7
const char* const kEllipsis = "\xE2\x80\xA6";   // U+2026

// A scene's up-axis segment: "Y up", "Z up", "-Y up".
std::string up_label(caliper_scene::Axis a) {
    const char* n = caliper_scene::axis_name(a);   // "+y", "-z"
    std::string s = n[0] == '-' ? "-" : "";
    s += char(n[1] - 'a' + 'A');
    return s + " up";
}

// A header tool: a word in a thin outlined box, as the browser element's
// tool buttons; bronze while pressed. True when clicked.
bool tool_button(const Look& L, const char* id, const char* text, bool pressed, ImVec2 pos, float h) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImRect bb(pos, ImVec2(pos.x + ts.x + 12.0f, pos.y + h));
    const ImGuiID gid = w->GetID(id);
    if (!ImGui::ItemAdd(bb, gid)) return false;
    bool hovered = false, held = false;
    const bool clicked = ImGui::ButtonBehavior(bb, gid, &hovered, &held);
    ImDrawList* dl = w->DrawList;
    const ImU32 edge = pressed ? L.accent : L.rule;
    dl->AddRect(bb.Min, bb.Max, edge, 3.0f);
    const ImU32 ink = pressed ? L.accent : hovered ? L.text : L.faint;
    dl->AddText(ImVec2(bb.Min.x + 6.0f, bb.Min.y + (h - ts.y) * 0.5f), ink, text);
    return clicked;
}

float tool_width(const char* text) { return ImGui::CalcTextSize(text).x + 12.0f; }

}  // namespace

void PanelChrome::inherit_placement(const PanelChrome& previous) {
    placed = previous.placed;
    pos_x = previous.pos_x;
    pos_y = previous.pos_y;
    size_x = previous.size_x;
    size_y = previous.size_y;
}

void PanelChrome::report(ImVec2 origin, ImVec2 size, std::array<double, 4> window, bool y_down) {
    geo_area[0] = origin.x;
    geo_area[1] = origin.y;
    geo_area[2] = size.x;
    geo_area[3] = size.y;
    std::copy(window.begin(), window.end(), geo_window);
    geo_ydown = y_down;
    geo_valid = true;
}

void PanelChrome::report_scene(ImVec2 origin, ImVec2 size, std::string text) {
    report(origin, size);
    geo_text = std::move(text);
}

void PanelChrome::set_scale_bar(ImVec2 min, ImVec2 max) {
    geo_bar[0] = min.x;
    geo_bar[1] = min.y;
    geo_bar[2] = max.x;
    geo_bar[3] = max.y;
}

void PanelChrome::prepare_window(CaliperCore* core, ImVec2 content) {
    if (!placed) {
        const float lw = (float)core->canvas_w / core->scale;
        const float lh = (float)core->canvas_h / core->scale;
        const ImGuiStyle& st = ImGui::GetStyle();
        const float chrome_w = st.WindowPadding.x * 2.0f;
        const float chrome_h = ImGui::GetFrameHeight() + st.WindowPadding.y * 2.0f +
                               ImGui::GetFrameHeightWithSpacing();
        const float ww = std::max(200.0f, std::min(content.x + chrome_w, lw * 0.9f));
        const float wh = std::max(120.0f, std::min(content.y + chrome_h, lh * 0.9f));
        const ImVec2 position = core->tiles.next(*core, ww, wh);
        pos_x = position.x;
        pos_y = position.y;
        size_x = ww;
        size_y = wh;
        placed = true;
    }
    ImGui::SetNextWindowPos(ImVec2(pos_x, pos_y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(size_x, size_y), ImGuiCond_FirstUseEver);
}

std::string window_label(const View& v) { return v.name + "###caliper.view." + v.name; }

// The host's mono face, found by the file name it was loaded from, or null.
ImFont* mono_face() {
    for (ImFont* f : ImGui::GetIO().Fonts->Fonts)
        if (std::strstr(f->GetDebugName(), "Code") || std::strstr(f->GetDebugName(), "Mono")) return f;
    return nullptr;
}

bool begin_window(CaliperCore* core, View& v, ImVec2 content) {
    if (!window_before(core, v.name)) v.prepare_window(core, content);
    // The resize grip only under the pointer: a view resizes from its edges.
    ImGui::PushStyleColor(ImGuiCol_ResizeGrip, 0);
    const bool open = ImGui::Begin(window_label(v).c_str(), nullptr,
                                   window_flags() | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                       (core->views_bare ? ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                               ImGuiWindowFlags_NoMove : 0));
    ImGui::PopStyleColor();
    window_after(core, v.name);
    return open;
}

// `s` cut to `w` with an ellipsis, "" when not even that fits.
std::string fit_text(const std::string& s, float w) {
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    const float ell = ImGui::CalcTextSize(kEllipsis).x;
    if (ell > w) return {};
    std::string t = s;
    while (!t.empty()) {
        // One whole UTF-8 character off the end.
        while (!t.empty()) {
            const unsigned char c = (unsigned char)t.back();
            t.pop_back();
            if ((c & 0xC0) != 0x80) break;
        }
        while (!t.empty() && t.back() == ' ') t.pop_back();
        if (ImGui::CalcTextSize((t + kEllipsis).c_str()).x <= w) return t + kEllipsis;
    }
    return {};
}

// The view's header, as the browser element's: the name on the left (ImGui's
// title bar draws it), then on the right a compact info string, the tools
// (pause for every view, log for plots, follow for a series, rotate for 3-D
// points, the up-axis segments and the display menu of a scene) and a status
// dot: bronze while the stream is live and the view has data, an outline
// while it waits for its first data, grey once the stream has ended. The
// header lives in the window's title bar; in a docked window, whose tab
// carries the name, it takes the first line of the content. What does not
// fit goes, the info first (cut with an ellipsis), then the tools; nothing
// overlaps the name.
void draw_header(CaliperCore* core, CaliperLiveViewsState* S, View& v, unsigned tools) {
    if (core->views_bare) return;
    const Look& L = S->look;
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (w->SkipItems) return;
    const ImGuiStyle& st = ImGui::GetStyle();
    const bool title = !(w->Flags & ImGuiWindowFlags_NoTitleBar) && !w->DockIsActive && w->TitleBarHeight > 0.0f;
    ImRect r;
    float left;
    if (title) {
        r = w->TitleBarRect();
        left = r.Min.x + st.FramePadding.x + ImGui::CalcTextSize(v.name.c_str(), nullptr, true).x + 14.0f;
    } else {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float hh = ImGui::GetFrameHeight();
        r = ImRect(p, ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y + hh));
        ImGui::Dummy(ImVec2(r.GetWidth(), hh));
        left = r.Min.x;
    }
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImGui::PushClipRect(r.Min, r.Max, false);
    ImDrawList* dl = w->DrawList;
    const float cy = std::floor((r.Min.y + r.Max.y) * 0.5f) + 0.5f;
    float right = r.Max.x - st.FramePadding.x;

    // The dot.
    if (S->stream) {
        const ImVec2 c(right - 4.0f, cy);
        if (v.updates == 0) dl->AddCircle(c, 3.5f, L.faint, 12, 1.0f);
        else dl->AddCircleFilled(c, 4.0f, S->stream == 2 ? L.rule : L.accent, 12);
        right -= 8.0f + 10.0f;
    }

    // The tools, right to left, in the small size.
    if (L.small_size > 0.0f) ImGui::PushFont(nullptr, L.small_size);
    struct T {
        Tool bit;
        std::string id;
        std::string text;
        bool pressed;
        caliper_scene::Axis axis = caliper_scene::Axis::PosY;   // kToolUp: the segment's axis
    };
    std::vector<T> all = {
        {kToolPause, "##caliper.tool.pause", S->paused ? "paused" : "pause", S->paused},
        {kToolLog, "##caliper.tool.log", "log", v.log_y},
        {kToolFollow, "##caliper.tool.follow", "follow", v.follow},
        {kToolRotate, "##caliper.tool.rotate", "rotate", v.panel.rotating()},
    };
    // A scene's up-axis switch, one segment per mode with the active one pressed, and its display menu.
    SceneView* scene = (tools & (kToolUp | kToolDisplay)) ? scene_view(v) : nullptr;
    if (scene && (tools & kToolUp))
        for (caliper_scene::Axis a : scene->up_choices())
            all.push_back({kToolUp, std::string("##caliper.tool.up.") + caliper_scene::axis_name(a), up_label(a),
                           scene->up_mode() == a, a});
    if (scene && (tools & kToolDisplay)) all.push_back({kToolDisplay, "##caliper.tool.display", "display", false});
    float tools_w = 0.0f;
    for (const T& t : all)
        if (tools & t.bit) tools_w += tool_width(t.text.c_str()) + 4.0f;
    const float th = std::min(r.GetHeight() - 4.0f, ImGui::GetFontSize() + 6.0f);
    if (tools_w > 0.0f && right - tools_w >= left) {
        float x = right - tools_w + 4.0f;
        for (const T& t : all) {
            if (!(tools & t.bit)) continue;
            if (tool_button(L, t.id.c_str(), t.text.c_str(), t.pressed, ImVec2(x, std::floor(cy - th * 0.5f)), th)) {
                if (t.bit == kToolPause) caliper_core_live_set_paused(core, !S->paused);
                else if (t.bit == kToolUp) scene->switch_up(t.axis);   // the camera only: the producer is not told
                else if (t.bit == kToolDisplay) ImGui::OpenPopup(kSceneDisplayMenu);
                else if (t.bit == kToolLog) v.toggle_log(S->events, v.name);
                else if (t.bit == kToolFollow) v.toggle_follow(S->events, v.name);
                else if (t.bit == kToolRotate) {
                    v.panel.set_rotation(!v.panel.rotating());
                    emit(S->events, v.name, "toggle", Detail().text("name", "rotate").flag("on", v.panel.rotating()).str());
                }
            }
            x += tool_width(t.text.c_str()) + 4.0f;
        }
        right -= tools_w + 6.0f;
    }
    if (L.small_size > 0.0f) ImGui::PopFont();

    // The info string, in mono, right-aligned before the tools.
    const std::string info = info_text(core, v);
    if (!info.empty() && right > left) {
        ImGui::PushFont(L.mono, L.mono_size);
        const std::string t = fit_text(info, right - left);
        if (!t.empty()) {
            const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
            dl->AddText(ImVec2(right - ts.x, cy - ts.y * 0.5f), L.faint, t.c_str());
        }
        ImGui::PopFont();
    }
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(cursor);
}

// The host's row under the header (a data view picker), at the cursor.
float under_header(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    if (core->views_bare || !S->under_header) return 0.0f;
    return S->under_header(v, ImGui::GetContentRegionAvail().x);
}

// Under the header with CALIPER_VIEWS_DEBUG=1: the view's diagnostics on one
// line, cut to the window's width.
void debug_line(const CaliperCore* core, const std::string& text) {
    if (core->views_bare || !views_debug(core)) return;
    const std::string t = fit_text(text, ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(t.c_str());
}

// "seq 41  lat 2.3 ms  upd 41  drop 0  [paused]"; "rel lat" when the stamps came
// from another clock (CALIPER_LIVE_APPLY_STAMP_RELATIVE).
void telemetry(char* buf, size_t cap, const CaliperLiveViewsState* S, const View& v) {
    char latency[32] = {};
    if (v.stamp_ns)
        std::snprintf(latency, sizeof latency, "  %s %.1f ms", v.latency_relative ? "rel lat" : "lat", v.latency_ms);
    std::snprintf(buf, cap, "seq %llu%s  upd %llu  drop %llu%s",
                  (unsigned long long)v.seq, latency,
                  (unsigned long long)v.updates,
                  (unsigned long long)v.dropped, S->paused ? "  [paused]" : "");
}

std::string info_text(const CaliperCore* core, const View& v) {
    char b[200];
    switch (v.kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
        case CALIPER_LIVE_KIND_IMAGE:
            for (const auto& tv : core->views)
                if (tv.name == v.name && tv.tex) {
                    if (v.kind == CALIPER_LIVE_KIND_IMAGE) {
                        std::snprintf(b, sizeof b, "%d%s%d RGBA", tv.h, kTimes, tv.w);
                    } else {
                        std::snprintf(b, sizeof b, "%d%s%d  %s %s %s", tv.h, kTimes, tv.w, fmt4(tv.vmin).c_str(),
                                      kEllipsis, fmt4(tv.vmax).c_str());
                    }
                    return b;
                }
            return {};
        case CALIPER_LIVE_KIND_POINTS: {
            const int32_t labels = v.buffers.labels();
            std::string label = labels ? std::to_string(labels) + " classes"
                                : v.buffers.current().aux ? std::string("values")
                                                          : std::string();
            std::snprintf(b, sizeof b, "%lld points  %d-D%s%s", (long long)v.count, v.buffers.dimensions(),
                          label.empty() ? "" : "  ", label.c_str());
            return b;
        }
        case CALIPER_LIVE_KIND_SERIES:
            if (v.numeric.samples().empty()) return {};
            std::snprintf(b, sizeof b, "%llu steps  last %s", (unsigned long long)(v.numeric.start() + v.numeric.samples().size()),
                          fmt4(v.numeric.samples().back()).c_str());
            return b;
        case kKindScene:
            if (const SceneView* sv = scene_view(v)) return sv->info();
            return {};
        case CALIPER_LIVE_KIND_HISTOGRAM: {
            double total = 0.0;
            for (float c : v.numeric.samples()) total += c;
            std::snprintf(b, sizeof b, "%zu bins  %s %s %s  n %s", v.numeric.samples().size(), fmt4(v.numeric.low()).c_str(), kEllipsis,
                          fmt4(v.numeric.high()).c_str(), fmt4(total).c_str());
            return b;
        }
        default:
            return {};
    }
}

}  // namespace caliper_live_views
