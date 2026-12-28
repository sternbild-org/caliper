// An ImPlot3D-style frame around the data, so a still image reads in depth:
// the box's twelve edges, tick marks and labels on one silhouette edge of
// each axis with the axis's name, and a faint grid on the floor, the face
// across the up axis that lies behind the data. The back layer (the edges
// between two faces turned away from the camera, and the grid) is drawn
// under the points' image, whose ground is transparent in 3-D, and the front
// layer (every other edge, the ticks and the labels) over it: everything in
// the box is in front of its back faces and behind its front faces, so the
// order gives the depth without a depth buffer. sdk/js/views/box3d.ts draws
// the same frame for the TypeScript views.
#include "runtime/live/live_points_box.h"

#include "runtime/live/live_views_state.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace caliper_live_views {
namespace {

Clip4 clip_of(const float m[16], V3 p) {
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14], m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15]};
}

ImVec2 screen_of(const Clip4& c, ImVec2 p0, ImVec2 sz) {
    return ImVec2(p0.x + (c.x / c.w * 0.5f + 0.5f) * sz.x, p0.y + (0.5f - c.y / c.w * 0.5f) * sz.y);
}

// A segment's part in front of the near plane (clip z >= 0), on screen.
bool clip_segment(Clip4 a, Clip4 b, ImVec2 p0, ImVec2 sz, ImVec2* sa, ImVec2* sb) {
    if (a.z < 0.0f && b.z < 0.0f) return false;
    auto lerp = [](const Clip4& p, const Clip4& q, float t) {
        return Clip4{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t, p.w + (q.w - p.w) * t};
    };
    if (a.z < 0.0f) a = lerp(a, b, a.z / (a.z - b.z));
    else if (b.z < 0.0f) b = lerp(b, a, b.z / (b.z - a.z));
    if (!(a.w > 1e-9f) || !(b.w > 1e-9f)) return false;
    *sa = screen_of(a, p0, sz);
    *sb = screen_of(b, p0, sz);
    return true;
}

// Round ticks in [lo, hi], about n of them (sdk/js/views/plot.ts, ticks()).
std::vector<double> nice_ticks(double lo, double hi, int n, double* step_out) {
    std::vector<double> out;
    *step_out = 1.0;
    if (!(hi > lo) || !std::isfinite(lo) || !std::isfinite(hi)) return out;
    const double raw = (hi - lo) / std::max(1, n);
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double r = raw / mag;
    const double step = (r < 1.5 ? 1 : r < 3 ? 2 : r < 7 ? 5 : 10) * mag;
    *step_out = step;
    for (double t = std::ceil(lo / step) * step; t <= hi + step * 1e-9 && out.size() < 32; t += step)
        out.push_back(std::fabs(t) < step * 1e-9 ? 0.0 : t);
    return out;
}

// A tick's label as the browser's axes print it (plot.ts, fmtTick).
std::string tick_text(double v, double step) {
    char b[48];
    if (std::fabs(v) >= 1e5 || (std::fabs(v) < 1e-3 && v != 0.0)) {
        std::snprintf(b, sizeof b, "%.2e", v);   // JavaScript's toExponential(2), "e+05" as "e5"
        const std::string s = b;
        const size_t e = s.find('e');
        if (e == std::string::npos) return s;
        std::string mant = s.substr(0, e), ex = s.substr(e + 1);
        const bool neg = !ex.empty() && ex[0] == '-';
        if (!ex.empty() && (ex[0] == '+' || ex[0] == '-')) ex.erase(0, 1);
        while (ex.size() > 1 && ex[0] == '0') ex.erase(0, 1);
        return mant + "e" + (neg ? "-" : "") + ex;
    }
    const int decimals = std::min(6, std::max(0, (int)-std::floor(std::log10(step) + 1e-9)));
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

int corner_index(int a, int at, int a1, int u, int a2, int w) {
    int bits[3];
    bits[a] = at;
    bits[a1] = u;
    bits[a2] = w;
    return bits[0] | (bits[1] << 1) | (bits[2] << 2);
}

V3 box_point(const float b[6], int a, double t, int a1, int u, int a2, int w) {
    float c[3];
    c[a] = (float)t;
    c[a1] = b[2 * a1 + u];
    c[a2] = b[2 * a2 + w];
    return {c[0], c[1], c[2]};
}

}  // namespace

BoxFrame box_frame(const float box[6], V3 eye, const float mvp[16], ImVec2 p0, ImVec2 sz) {
    BoxFrame f;
    std::memcpy(f.b, box, sizeof f.b);
    std::memcpy(f.m, mvp, sizeof f.m);
    for (int i = 0; i < 8; ++i)
        f.corner[i] = clip_of(mvp, V3{box[(i & 1) ? 1 : 0], box[(i & 2) ? 3 : 2], box[(i & 4) ? 5 : 4]});
    const float e[3] = {eye.x, eye.y, eye.z};
    for (int a = 0; a < 3; ++a) {
        f.front[a][0] = e[a] < box[2 * a];       // the face at the low end faces -a
        f.front[a][1] = e[a] > box[2 * a + 1];
    }
    // The floor: the low face across the up axis, or the high one when the
    // camera is below the box, whichever is behind the data.
    f.floor_side = eye.y < box[2] ? 1 : 0;
    const Clip4 cc = clip_of(mvp, V3{0.5f * (box[0] + box[1]), 0.5f * (box[2] + box[3]), 0.5f * (box[4] + box[5])});
    f.centre = cc.w > 1e-9f ? screen_of(cc, p0, sz) : ImVec2(p0.x + sz.x * 0.5f, p0.y + sz.y * 0.5f);
    for (int a = 0; a < 3; ++a) {
        const int a1 = (a + 1) % 3, a2 = (a + 2) % 3;
        float best = 0.0f, len = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const int u = k & 1, w = k >> 1;
            if ((int)f.front[a1][u] + (int)f.front[a2][w] != 1) continue;   // a silhouette edge
            const Clip4 A = f.corner[corner_index(a, 0, a1, u, a2, w)], B = f.corner[corner_index(a, 1, a1, u, a2, w)];
            if (A.z < 0.0f || B.z < 0.0f || !(A.w > 1e-9f) || !(B.w > 1e-9f)) continue;
            const ImVec2 sa = screen_of(A, p0, sz), sb = screen_of(B, p0, sz);
            // x and z label their lowest silhouette edge on screen, y its leftmost.
            const float key = a == 1 ? -(sa.x + sb.x) : sa.y + sb.y;
            if (f.label_edge[a] < 0 || key > best) {
                best = key;
                f.label_edge[a] = k;
                len = std::hypot(sb.x - sa.x, sb.y - sa.y);
            }
        }
        if (f.label_edge[a] >= 0 && len < 24.0f) f.label_edge[a] = -1;   // too short to label
        // About one tick every 50 px along the edge.
        const int n = f.label_edge[a] >= 0 ? std::clamp((int)std::floor(len / 50.0f), 3, 8) : 4;
        f.ticks[a] = nice_ticks(box[2 * a], box[2 * a + 1], n, &f.step[a]);
    }
    return f;
}

// The back layer: the grid on the floor at the x and z ticks, and the back edges.
void draw_box_back(ImDrawList* dl, const BoxFrame& f, ImVec2 p0, ImVec2 sz, const BoxInk& ink) {
    ImVec2 sa, sb;
    const int fs = f.floor_side;
    for (int ax : {0, 2}) {
        const int other = ax == 0 ? 2 : 0;
        for (double t : f.ticks[ax]) {
            const V3 a = box_point(f.b, ax, t, 1, fs, other, 0);
            const V3 b = box_point(f.b, ax, t, 1, fs, other, 1);
            if (clip_segment(clip_of(f.m, a), clip_of(f.m, b), p0, sz, &sa, &sb)) dl->AddLine(sa, sb, ink.grid, 1.0f);
        }
    }
    for (int a = 0; a < 3; ++a) {
        const int a1 = (a + 1) % 3, a2 = (a + 2) % 3;
        for (int k = 0; k < 4; ++k) {
            const int u = k & 1, w = k >> 1;
            if (f.front[a1][u] || f.front[a2][w]) continue;
            if (clip_segment(f.corner[corner_index(a, 0, a1, u, a2, w)], f.corner[corner_index(a, 1, a1, u, a2, w)],
                             p0, sz, &sa, &sb))
                dl->AddLine(sa, sb, ink.back, 1.0f);
        }
    }
}

// The front layer: the other edges, the ticks and their labels pointing away
// from the box's centre, and each axis's name beyond them; a label that would
// overlap the one before it is left out. `labels` gets the labels drawn, as
// "x=-4|0|4;y=...;z=..." (box3d.ts reports the same).
void draw_box_front(ImDrawList* dl, const BoxFrame& f, ImVec2 p0, ImVec2 sz, const BoxInk& ink, std::string* labels) {
    ImVec2 sa, sb;
    labels->clear();
    for (int a = 0; a < 3; ++a) {
        const int a1 = (a + 1) % 3, a2 = (a + 2) % 3;
        for (int k = 0; k < 4; ++k) {
            const int u = k & 1, w = k >> 1;
            if (!f.front[a1][u] && !f.front[a2][w]) continue;
            if (clip_segment(f.corner[corner_index(a, 0, a1, u, a2, w)], f.corner[corner_index(a, 1, a1, u, a2, w)],
                             p0, sz, &sa, &sb))
                dl->AddLine(sa, sb, ink.edge, 1.0f);
        }
    }
    auto size_of = [&](const char* t) {
        return ink.font ? ink.font->CalcTextSizeA(ink.font_px, FLT_MAX, 0.0f, t) : ImGui::CalcTextSize(t);
    };
    for (int a = 0; a < 3; ++a) {
        const int k = f.label_edge[a];
        if (k < 0) continue;
        const int a1 = (a + 1) % 3, a2 = (a + 2) % 3, u = k & 1, w = k >> 1;
        const ImVec2 ea = screen_of(f.corner[corner_index(a, 0, a1, u, a2, w)], p0, sz);
        const ImVec2 eb = screen_of(f.corner[corner_index(a, 1, a1, u, a2, w)], p0, sz);
        const ImVec2 mid((ea.x + eb.x) * 0.5f, (ea.y + eb.y) * 0.5f);
        float dx = mid.x - f.centre.x, dy = mid.y - f.centre.y;
        const float dlen = std::hypot(dx, dy);
        if (dlen > 1e-3f) { dx /= dlen; dy /= dlen; } else { dx = 0.0f; dy = 1.0f; }
        const float al_x = 0.5f - 0.5f * dx, al_y = 0.5f - 0.5f * dy;
        float reach = 0.0f;
        ImVec2 last_min(1e30f, 1e30f), last_max(-1e30f, -1e30f);
        std::string drawn;
        for (double t : f.ticks[a]) {
            const Clip4 c = clip_of(f.m, box_point(f.b, a, t, a1, u, a2, w));
            if (!(c.w > 1e-9f) || c.z < 0.0f) continue;
            const ImVec2 s = screen_of(c, p0, sz);
            dl->AddLine(s, ImVec2(s.x + dx * 4.0f * ink.k, s.y + dy * 4.0f * ink.k), ink.tick, 1.0f);
            const std::string text = tick_text(t, f.step[a]);
            const ImVec2 ts = size_of(text.c_str());
            const ImVec2 at(s.x + dx * 7.0f * ink.k - ts.x * al_x, s.y + dy * 7.0f * ink.k - ts.y * al_y);
            const ImVec2 bmax(at.x + ts.x, at.y + ts.y);
            if (at.x < last_max.x + 3.0f && bmax.x > last_min.x - 3.0f && at.y < last_max.y && bmax.y > last_min.y)
                continue;
            dl->AddText(ink.font, ink.font_px, at, ink.text, text.c_str());
            drawn += (drawn.empty() ? "" : "|") + text;
            last_min = at;
            last_max = bmax;
            reach = std::max(reach, std::fabs(dx) * ts.x + std::fabs(dy) * ts.y);
        }
        if (!drawn.empty()) *labels += std::string(labels->empty() ? "" : ";") + "xyz"[a] + "=" + drawn;
        const char name[2] = {"xyz"[a], 0};
        const ImVec2 ns = size_of(name);
        const float off = 7.0f * ink.k + reach + 8.0f * ink.k;
        dl->AddText(ink.font, ink.font_px, ImVec2(mid.x + dx * off - ns.x * al_x, mid.y + dy * off - ns.y * al_y),
                    ink.text, name);
    }
}

// The data's box: the producer's bbox, else the payload's own extent (cached
// per update). False before the first data.
bool PointsBox::bounds(const float* bbox, const PointsPayload* points, uint64_t updates, float out[6]) {
    if (bbox) {
        std::memcpy(out, bbox, 6 * sizeof(float));
        return true;
    }
    if (!points || !points->pos_cpu) return false;
    if (box_for != updates) {
        box_for = updates;
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        const float* P = (const float*)points->pos_cpu;
        const uint64_t n = points->n, stride = n > (4u << 20) ? (n + (4u << 20) - 1) / (4u << 20) : 1;
        for (uint64_t i = 0; i < n; i += stride) {
            const float* q = P + 3 * i;
            if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[2])) continue;
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], q[k]); hi[k] = std::max(hi[k], q[k]); }
        }
        have_box = lo[0] <= hi[0];
        for (int k = 0; k < 3; ++k) { box[2 * k] = lo[k]; box[2 * k + 1] = hi[k]; }
    }
    if (have_box) std::memcpy(out, box, 6 * sizeof(float));
    return have_box;
}

}  // namespace caliper_live_views
