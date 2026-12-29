// The image and heatmap panel maps screen positions to source cells.
#include "runtime/live/live_images.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_chrome.h"
#include "runtime/live/live_panel_gesture.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/tensor_bridge/tensor_bridge.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using caliper_embed_views::TensorView;

namespace caliper_live_views {
namespace {

// ---- heatmap / image overlay on the v1.2 window -----------------------------
// The payload axes of a heatmap or image: rows, columns and, for a mosaic,
// the tile axis (wire protocol v3, Payload axes).
struct CellAxes {
    const caliper_live::PayloadAxis* row = nullptr;
    const caliper_live::PayloadAxis* col = nullptr;
    const caliper_live::PayloadAxis* tile = nullptr;
};
CellAxes cell_axes(const View& v) {
    const auto& a = v.map.axes;
    CellAxes c;
    if (v.map.tile_cols > 0 && a.size() == 3) {
        c.tile = &a[0]; c.row = &a[1]; c.col = &a[2];
    } else {
        if (a.size() > 0) c.row = &a[0];
        if (a.size() > 1) c.col = &a[1];
    }
    return c;
}

// Where payload cell (r, c) is in the source: the tile (-1: not a mosaic) and
// the row and column inside it.
void locate(const View& v, const CellAxes& ax, int64_t r, int64_t c, int64_t* tile, int64_t* rr, int64_t* cc) {
    if (!ax.tile || !ax.row || !ax.col || ax.row->size <= 0 || ax.col->size <= 0) {
        *tile = -1; *rr = r; *cc = c;
        return;
    }
    *tile = (r / ax.row->size) * v.map.tile_cols + c / ax.col->size;
    *rr = r % ax.row->size;
    *cc = c % ax.col->size;
}

// A pick or hover of a cell: the source indices of its first position, the
// tile of a mosaic, and its value when it is a finite heatmap value.
std::string cell_detail(const View& v, const TensorView& tv, int64_t r, int64_t c, const uint8_t* cpu) {
    const CellAxes ax = cell_axes(v);
    int64_t tile, rr, cc;
    locate(v, ax, r, c, &tile, &rr, &cc);
    Detail d;
    d.integer("row", source_index(ax.row, rr)).integer("col", source_index(ax.col, cc));
    if (tile >= 0) d.integer("tile", source_index(ax.tile, tile));
    if (v.kind == CALIPER_LIVE_KIND_HEATMAP && cpu) {
        const float x = ((const float*)cpu)[(size_t)r * (size_t)tv.w + (size_t)c];
        if (std::isfinite(x)) d.num("value", (double)x);
    }
    return d.str();
}

// The browser heatmap's selection (sdk/js/views/heatmap.ts): the cells a
// drag from (x0, y0) to (x1, y1) covers (columns x, rows y, in cells), kept
// inside the tile where the drag began in a mosaic. Empty when r1 <= r0.
void select_cells(const View& v, int64_t rows, int64_t cols, double x0, double y0, double x1, double y1,
                  int64_t* r0, int64_t* r1, int64_t* c0, int64_t* c1) {
    const CellAxes ax = cell_axes(v);
    int64_t rlo = 0, rhi = rows, clo = 0, chi = cols;
    if (v.map.tile_cols > 0 && ax.row && ax.col && ax.row->size > 0 && ax.col->size > 0) {
        const int64_t tr = (int64_t)std::floor(std::clamp(y0, 0.0, (double)(rows - 1)) / (double)ax.row->size);
        const int64_t tc = (int64_t)std::floor(std::clamp(x0, 0.0, (double)(cols - 1)) / (double)ax.col->size);
        rlo = tr * ax.row->size; rhi = rlo + ax.row->size;
        clo = tc * ax.col->size; chi = clo + ax.col->size;
    }
    auto cr = [&](double x) { return std::clamp((int64_t)x, rlo, rhi); };
    auto cc = [&](double x) { return std::clamp((int64_t)x, clo, chi); };
    *c0 = cc(std::floor(std::min(x0, x1)));
    *c1 = cc(std::ceil(std::max(x0, x1)));
    *r0 = cr(std::floor(std::min(y0, y1)));
    *r1 = cr(std::ceil(std::max(y0, y1)));
}

std::string cells_detail(const View& v, int64_t r0, int64_t r1, int64_t c0, int64_t c1) {
    const CellAxes ax = cell_axes(v);
    int64_t tile, rr, cc;
    locate(v, ax, r0, c0, &tile, &rr, &cc);
    int64_t ra, rb, ca, cb;
    source_range(ax.row, rr, rr + (r1 - r0), &ra, &rb);
    source_range(ax.col, cc, cc + (c1 - c0), &ca, &cb);
    Detail d;
    d.ipair("rows", ra, rb).ipair("cols", ca, cb);
    if (tile >= 0) d.integer("tile", source_index(ax.tile, tile));
    return d.str();
}

// Evenly spaced round integer ticks in [lo, hi], about n of them (plot.ts).
std::vector<int64_t> index_ticks(double lo, double hi, int n) {
    std::vector<int64_t> out;
    if (!(hi >= lo) || !std::isfinite(lo) || !std::isfinite(hi)) return out;
    const double raw = std::max(hi - lo, 1e-9) / std::max(1, n);
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double r = raw / mag;
    const double step = std::max(1.0, std::round((r < 1.5 ? 1 : r < 3 ? 2 : r < 7 ? 5 : 10) * mag));
    for (double t = std::ceil(lo / step) * step; t <= hi + step * 1e-9 && out.size() < 64; t += step)
        out.push_back((int64_t)std::llround(t));
    return out;
}

// The browser element's axes around a heatmap or image (sdk/js/views/plot.ts,
// drawAxes): a frame, ticks at cell centres labelled with source indices
// through the payload axes (a mosaic's per cell), the dims' names, and for a
// heatmap the colorbar at the right. Cells [x0, x1) x [y0, y1) are in view.
void draw_cell_axes(const View& v, const TensorView& tv, ImDrawList* dl, float ax, float ay, float aw, float ah,
                    double x0, double x1, double y0, double y1, float fs, float text_px, ImFont* font,
                    ImU32 faint_ink, ImU32 rule_ink) {
    // The given ink, else the browser element's.
    const ImU32 rule = rule_ink ? rule_ink : sternbild::col::plot_rule;
    const ImU32 faint = faint_ink ? faint_ink : sternbild::col::plot_faint;
    ImFont* mono = font ? font : mono_face();   // else the current face
    // fs sets the layout (10.5 is the browser's), text_px the type's ImGui size.
    const float k = fs / 10.5f;
    dl->AddRect(ImVec2(std::round(ax) - 0.5f, std::round(ay) - 0.5f),
                ImVec2(std::round(ax + aw) + 0.5f, std::round(ay + ah) + 0.5f), rule);
    const CellAxes cax = cell_axes(v);
    auto label = [&](const caliper_live::PayloadAxis* a, int64_t i) {
        const int64_t per = cax.tile && a && a->size > 0 ? a->size : INT64_MAX;
        return std::to_string(source_index(a, per == INT64_MAX ? i : i % per));
    };
    auto text = [&](ImVec2 p, const std::string& s, float align_x, float align_y) {
        const ImVec2 ts = mono ? mono->CalcTextSizeA(text_px, FLT_MAX, 0.0f, s.c_str()) : ImGui::CalcTextSize(s.c_str());
        dl->AddText(mono, text_px, ImVec2(p.x - ts.x * align_x, p.y - ts.y * align_y), faint, s.c_str());
    };
    const float sx = aw / (float)(x1 - x0), sy = ah / (float)(y1 - y0);
    for (int64_t c : index_ticks(std::max(x0 - 0.5, 0.0), std::min(x1 - 0.5, (double)tv.w - 1), std::max(2, (int)(aw / (70 * k))))) {
        const float x = std::round(ax + (float)(c + 0.5 - x0) * sx) + 0.5f;
        if (x < ax - 0.5f || x > ax + aw + 0.5f) continue;
        dl->AddLine(ImVec2(x, ay + ah + 0.5f), ImVec2(x, ay + ah + 4.5f), rule);
        text(ImVec2(x, ay + ah + 6.0f * k), label(cax.col, c), 0.5f, 0.0f);
    }
    for (int64_t r : index_ticks(std::max(y0 - 0.5, 0.0), std::min(y1 - 0.5, (double)tv.h - 1), std::max(2, (int)(ah / (36 * k))))) {
        const float y = std::round(ay + (float)(r + 0.5 - y0) * sy) + 0.5f;
        if (y < ay - 0.5f || y > ay + ah + 0.5f) continue;
        dl->AddLine(ImVec2(ax - 0.5f, y), ImVec2(ax - 4.5f, y), rule);
        text(ImVec2(ax - 6.0f * k, y), label(cax.row, r), 1.0f, 0.5f);
    }
    if (cax.col && !cax.col->dim.empty()) text(ImVec2(ax + aw, ay + ah + 19.0f * k), cax.col->dim, 1.0f, 0.0f);
    if (cax.row && !cax.row->dim.empty()) text(ImVec2(ax - 6.0f * k, ay - 4.0f * k), cax.row->dim, 1.0f, 1.0f);
    if (v.kind == CALIPER_LIVE_KIND_HEATMAP) {
        // The colorbar: the colormap from its top (index 255) to its bottom.
        const uint32_t* lut = caliper_host::colormap_lut(tv.colormap);
        const float bx = ax + aw + 8.0f * k, bw = 8.0f * k;
        const int n = std::max(2, (int)std::floor(ah));
        for (int i = 0; lut && i < n; ++i) {
            const int idx = (int)std::lround(255.0 * (1.0 - (double)i / (n - 1)));
            const uint32_t c = lut[idx];
            dl->AddRectFilled(ImVec2(bx, ay + i * ah / n), ImVec2(bx + bw, ay + (i + 1) * ah / n + 0.5f),
                              IM_COL32(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, 255));
        }
        dl->AddRect(ImVec2(bx - 0.5f, ay - 0.5f), ImVec2(bx + bw + 0.5f, ay + ah + 0.5f), rule);
    }
}

}  // namespace

void Images::select(View& v, int rows, int cols, const Gesture& drag, const EventSink& sink) {
    int64_t r0, r1, c0, c1;
    select_cells(v, rows, cols, drag.d0x, drag.d0y, drag.d1x, drag.d1y, &r0, &r1, &c0, &c1);
    if (r1 > r0 && c1 > c0) {
        v.sel_r0 = r0;
        v.sel_r1 = r1;
        v.sel_c0 = c0;
        v.sel_c1 = c1;
        v.sel_rows = rows;
        v.sel_cols = cols;
        emit(sink, v.name, "select", cells_detail(v, r0, r1, c0, c1));
    } else if (v.sel_r1 > v.sel_r0) {
        v.sel_r0 = v.sel_r1 = 0;
        emit(sink, v.name, "select", "{}");
    }
}

void Images::reset_image(const EventSink& sink, const std::string& name) {
    zoom_fitted = true;
    if (sel_r1 > sel_r0) emit(sink, name, "select", "{}");
    sel_r0 = sel_r1 = sel_c0 = sel_c1 = 0;
}

void Images::fit_image(double kx, double ky) {
    if (!zoom_fitted) return;
    zoom_kx = kx;
    zoom_ky = ky;
    zoom_cx = zoom_w * 0.5;
    zoom_cy = zoom_h * 0.5;
}

void Images::draw_texture_overlay(CaliperCore* core, CaliperLiveViewsState* S, View& v) {
    TensorView* tv = nullptr;
    for (auto& t : core->views)
        if (t.name == v.name) { tv = &t; break; }
    // Only a windowed v1.2 view that views_draw began this frame (placed is set
    // on its first windowed draw); RAW views have no chrome by design.
    if (!tv || !tv->tex || !tv->placed || (tv->flags & CALIPER_VIEW_FLAG_RAW)) return;
    if (ImGui::Begin(window_label(v).c_str())) {   // appends to that window
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        const ImGuiStyle& st = ImGui::GetStyle();
        draw_header(core, S, v, kToolPause);
        // With CALIPER_VIEWS_DEBUG=1 the diagnostics take a line under the
        // image (the v1.2 window writes its own line above it); nothing is
        // ever drawn over the image.
        const bool debug = !core->views_bare && views_debug(core);
        if (debug) {
            char tel[160], line[200];
            telemetry(tel, sizeof tel, S, v);
            std::snprintf(line, sizeof line, "%s  %s", v.kind == CALIPER_LIVE_KIND_HEATMAP ? "heatmap" : "image", tel);
            const float y = wp.y + ws.y - st.WindowPadding.y - ImGui::GetTextLineHeight();
            const std::string t = fit_text(line, ws.x - 2.0f * st.WindowPadding.x);
            ImGui::GetWindowDrawList()->AddText(ImVec2(wp.x + st.WindowPadding.x, y), ImGui::GetColorU32(ImGuiCol_Text),
                                                t.c_str());
        }

        // The plot area and how cells map onto it: kx and ky screen units per
        // cell across and down, and the cell (wx0, wy0) at the area's top left.
        // The view pans and zooms like the browser element's heatmap, in the
        // app as in the browser, and draws the image itself: the wheel zooms
        // about the pointer, a drag pans, a double click fits it again. The
        // plot area takes the gestures, so a drag there never moves the
        // window; the title bar still does. Every view takes the browser
        // element's layout, in the app as on a page: axes of row and column
        // indices around the plot area, titled with the dims' names, a
        // colorbar beside a heatmap, a heatmap stretched to the area and an
        // image at equal aspect. Only a bare view without an event sink (an
        // embedder that draws its own chrome) keeps the plain fit with square
        // cells and no axes.
        const ImVec2 cs = ImGui::GetCursorStartPos();
        const bool ev = true;
        const bool page = core->views_bare ? (bool)S->events : true;
        const bool image = v.kind == CALIPER_LIVE_KIND_IMAGE;
        // The axes' type: the browser's 10.5 px on a page, the host's small
        // mono in a window; the margins grow with it.
        const float afs = core->views_bare ? 10.5f
                          : S->look.mono_size > 0.0f ? S->look.mono_size - 1.0f
                                                     : std::max(10.5f, ImGui::GetFontSize() * 0.85f);
        const float k = afs / 10.5f;
        // Margins of the element's heatmap view: tick labels left and below, a
        // colorbar right of a heatmap (sdk/js/views/heatmap.ts).
        const float ml = page ? 46.0f * k : 0.0f, mt = page ? 16.0f * k : 0.0f;
        const float mr = page ? (image ? 10.0f : 26.0f) * k : 0.0f;
        const float mb = (page ? 32.0f * k : 0.0f) + (debug ? ImGui::GetTextLineHeightWithSpacing() : 0.0f);
        // On a page the margins are the element's, from the plate's edges; in
        // a window, inside its padding.
        const bool plate = page && core->views_bare;
        const float pad_x = plate ? 0.0f : st.WindowPadding.x, pad_y = plate ? 0.0f : st.WindowPadding.y;
        const float ax = wp.x + (plate ? 0.0f : cs.x) + ml;
        // Under the header row of a docked window, and the v1.2 window's
        // diagnostics line in debug.
        ImGuiWindow* cw = ImGui::GetCurrentWindow();
        const float head = !core->views_bare && cw->DockIsActive ? ImGui::GetFrameHeight() + st.ItemSpacing.y : 0.0f;
        const float above = head + (debug ? ImGui::GetTextLineHeightWithSpacing() : 0.0f);
        // The host's row (a data view picker) under them, then the image.
        float extra = 0.0f;
        if (!core->views_bare && S->under_header) {
            ImGui::SetCursorScreenPos(ImVec2(wp.x + cs.x, wp.y + cs.y + above));
            extra = under_header(core, S, v);
        }
        const float ay = wp.y + (plate ? 0.0f : cs.y) + above + extra + mt;
        const float aw = wp.x + ws.x - pad_x - ax - mr;
        const float ah = wp.y + ws.y - pad_y - ay - mb;
        const ImVec2 m = ImGui::GetIO().MousePos;
        ImGuiIO& io = ImGui::GetIO();
        // A CPU payload's copy, or the MTLBuffer the v1.2 view still imports.
        const uint8_t* cpu = v.texture.pixels(*tv);
        tv->drawn_by_live = ev;
        if (aw < 1.0f || ah < 1.0f || tv->w <= 0 || tv->h <= 0) { ImGui::End(); return; }
        const double W = tv->w, H = tv->h;
        // The fit: equal units across and down (an image, or a heatmap off a
        // page), or a heatmap stretched to the area on a page.
        const double kfit = std::min(aw / W, ah / H);
        const double kxfit = page && !image ? aw / W : kfit, kyfit = page && !image ? ah / H : kfit;
        if (v.zoom_w != tv->w || v.zoom_h != tv->h) v.zoom_fitted = true;   // another payload shape
        v.zoom_w = tv->w;
        v.zoom_h = tv->h;
        v.fit_image(kxfit, kyfit);
        double kx = v.zoom_kx, ky = v.zoom_ky;
        double wx0 = v.zoom_cx - aw * 0.5 / kx, wy0 = v.zoom_cy - ah * 0.5 / ky;
        auto at = [&](ImVec2 p, double* cx, double* cy) {
            *cx = wx0 + (p.x - ax) / kx;
            *cy = wy0 + (p.y - ay) / ky;
        };
        auto px = [&](double cx, double cy) { return ImVec2(ax + (float)((cx - wx0) * kx), ay + (float)((cy - wy0) * ky)); };
        auto cell = [&](ImVec2 p, int64_t* r, int64_t* c) {
            if (p.x < ax || p.y < ay || p.x >= ax + aw || p.y >= ay + ah) return false;
            double cx, cy;
            at(p, &cx, &cy);
            if (!(cx >= 0.0 && cx < W && cy >= 0.0 && cy < H)) return false;
            *c = std::min<int64_t>(tv->w - 1, (int64_t)cx);
            *r = std::min<int64_t>(tv->h - 1, (int64_t)cy);
            return true;
        };
        bool active = false;
        if (ev) {
            // An invisible button over the content takes the gestures.
            if (v.sel_r1 > v.sel_r0 && (v.sel_rows != tv->h || v.sel_cols != tv->w)) v.sel_r0 = v.sel_r1 = 0;
            ImGui::SetCursorScreenPos(ImVec2(ax, ay));
            ImGui::InvisibleButton("##caliper.cells", ImVec2(aw, ah),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            active = ImGui::IsItemActive();
            const bool hovered = ImGui::IsItemHovered();
            const Gesture& g = v.gesture.state();
            const bool released = v.gesture.track(m, true);
            // Pan and zoom (a drag without shift, the wheel), and the fit. The
            // pan follows the pointer from where it last moved the view, so a
            // drag released in the frame it moved still pans.
            if ((g.down || released) && !g.selecting && g.moved && (m.x != g.lx || m.y != g.ly)) {
                v.zoom_fitted = false;
                v.zoom_cx -= (m.x - g.lx) / v.zoom_kx;
                v.zoom_cy -= (m.y - g.ly) / v.zoom_ky;
            }
            v.gesture.remember(m);
            if (hovered && io.MouseWheel != 0.0f) {
                double cx, cy;
                at(m, &cx, &cy);
                const double f = std::clamp(v.zoom_kx * std::exp(0.15 * (double)io.MouseWheel), kxfit * 1e-2, kxfit * 1e4) / v.zoom_kx;
                v.zoom_fitted = false;
                v.zoom_kx *= f;
                v.zoom_ky *= f;
                v.zoom_cx = cx - (m.x - (ax + aw * 0.5)) / v.zoom_kx;
                v.zoom_cy = cy - (m.y - (ay + ah * 0.5)) / v.zoom_ky;
            }
            if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) v.zoom_fitted = true;
            v.fit_image(kxfit, kyfit);
            kx = v.zoom_kx;
            ky = v.zoom_ky;
            wx0 = v.zoom_cx - aw * 0.5 / kx;
            wy0 = v.zoom_cy - ah * 0.5 / ky;
            if (g.down || released) {
                double cx, cy;
                at(m, &cx, &cy);
                v.gesture.track_cells(cx, cy);
            }
            if (released) {
                const bool had = v.sel_r1 > v.sel_r0;
                if (g.selecting && g.moved) {
                    select(v, tv->h, tv->w, g, S->events);
                } else if (!g.moved) {
                    // A shift-click clears the selection, which an empty detail reports.
                    if (g.selecting && had) {
                        v.sel_r0 = v.sel_r1 = 0;
                        emit(S->events, v.name, "select", "{}");
                    }
                    int64_t r, c;
                    if (cell(m, &r, &c)) emit(S->events, v.name, "pick", cell_detail(v, *tv, r, c, cpu));
                }
                v.gesture.end_selection();
            }

            // The image: the visible cells, nearest-sampled once a cell covers
            // a physical pixel or more so that cells read as cells.
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(ax, ay), ImVec2(ax + aw, ay + ah), true);
            const double c0 = std::max(wx0, 0.0), c1 = std::min(wx0 + aw / kx, W);
            const double r0 = std::max(wy0, 0.0), r1 = std::min(wy0 + ah / ky, H);
            if (c1 > c0 && r1 > r0) {
                const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
                const bool magnify = std::min(kx, ky) * core->scale >= 1.0;
                if (magnify && pio.DrawCallback_SetSamplerNearest) dl->AddCallback(pio.DrawCallback_SetSamplerNearest, nullptr);
                dl->AddImage((ImTextureID)tv->tex, px(c0, r0), px(c1, r1),
                             ImVec2((float)(c0 / W), (float)(r0 / H)), ImVec2((float)(c1 / W), (float)(r1 / H)));
                if (magnify && pio.DrawCallback_SetSamplerLinear) dl->AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
            }
            // The selection, and the drag that makes one.
            if (v.sel_r1 > v.sel_r0) {
                const ImVec2 a = px((double)v.sel_c0, (double)v.sel_r0), b = px((double)v.sel_c1, (double)v.sel_r1);
                dl->AddRectFilled(a, b, kSelFill);
                dl->AddRect(a, b, kSelLine, 0.0f, 0, 1.25f);
            }
            if (g.down && g.selecting && g.moved) {
                const ImVec2 a = px(g.d0x, g.d0y), b = px(g.d1x, g.d1y);
                const ImVec2 lo(std::min(a.x, b.x), std::min(a.y, b.y)), hi(std::max(a.x, b.x), std::max(a.y, b.y));
                dl->AddRectFilled(lo, hi, kSelFill);
                dl->AddRect(lo, hi, kSelLine, 0.0f, 0, 1.0f);
            }
            // A linked selection: each run of rows (or columns) that stand
            // for a selected item gets a band over the image, an outline and
            // a mark at the image's edge.
            if ((v.link.axis() == 2 || v.link.axis() == 3) && !v.link.items().empty()) {
                const bool rows = v.link.axis() == 2;
                const CellAxes cax = cell_axes(v);
                const caliper_live::PayloadAxis* ax = rows ? cax.row : cax.col;
                const int64_t n = rows ? tv->h : tv->w;
                const int64_t per = ax && cax.tile && ax->size > 0 ? ax->size : n;   // a mosaic repeats the axis per cell
                auto marked = [&](int64_t i) {
                    int64_t a, b;
                    source_range(ax, i % per, i % per + 1, &a, &b);
                    return v.link.intersects(a, b);
                };
                for (int64_t i = 0; i < n;) {
                    if (!marked(i)) { ++i; continue; }
                    int64_t j = i + 1;
                    while (j < n && marked(j)) ++j;
                    const ImVec2 p0 = rows ? px(0.0, (double)i) : px((double)i, 0.0);
                    const ImVec2 p1 = rows ? px(W, (double)j) : px((double)j, H);
                    dl->AddRectFilled(p0, p1, kSelFill);
                    dl->AddRect(p0, p1, kSelLine, 0.0f, 0, 1.5f);
                    dl->AddRectFilled(p0, rows ? ImVec2(p0.x + 4.0f, p1.y) : ImVec2(p1.x, p0.y + 4.0f), kSelLine);
                    i = j;
                }
            }
            dl->PopClipRect();
            if (page) {
                const bool house = !core->views_bare;
                draw_cell_axes(v, *tv, dl, ax, ay, aw, ah, wx0, wx0 + aw / kx, wy0, wy0 + ah / ky, afs,
                               house ? afs : afs * kMonoEm, house ? S->look.mono : nullptr, house ? S->look.faint : 0,
                               house ? S->look.rule : 0);
            }
        }
        v.report({ax, ay}, {aw, ah}, {wx0, wx0 + aw / kx, wy0, wy0 + ah / ky}, true);

        int64_t r = 0, c = 0;
        const bool in = !active && ImGui::IsWindowHovered() && cell(m, &r, &c);
        v.panel_events.set_hover_item(in ? r * tv->w + c : -1);
        if (in) {
            const int row = (int)r, col = (int)c;
            const size_t i = (size_t)row * (size_t)tv->w + (size_t)col;
            if (!cpu) {
                ImGui::SetTooltip("(%d, %d)\nvalue unavailable (payload not CPU-visible)", row, col);
            } else if (v.kind == CALIPER_LIVE_KIND_HEATMAP) {
                ImGui::SetTooltip("(%d, %d)\nvalue %.6g", row, col, (double)((const float*)cpu)[i]);
            } else {
                const uint8_t* q = cpu + i * 4;
                ImGui::SetTooltip("(%d, %d)\nrgba %u %u %u %u", row, col, q[0], q[1], q[2], q[3]);
            }
        }
        if (ev && !active)
            v.panel_events.emit_hover(S->events, v.name, v.panel_events.hover_item(),
                                      [&] { return cell_detail(v, *tv, r, c, cpu); });
    }
    ImGui::End();
}

}  // namespace caliper_live_views
