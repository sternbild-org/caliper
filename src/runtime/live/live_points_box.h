// The points box keeps the bounds for one update and draws the two layers of the 3-D frame.
// The frame thread owns the cache. Without a producer box or finite data, bounds returns false.
#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live_views {

struct PointsPayload;

class PointsBox {
public:
    bool bounds(const float* bbox, const PointsPayload* points, uint64_t updates, float out[6]);

private:
    float box[6] = {};
    bool have_box = false;
    uint64_t box_for = ~0ull;
};

struct BoxInk {
    ImU32 edge, back, grid, tick, text;
    ImFont* font;
    float font_px, k;   // the type's ImGui size; the layout's scale (10.5 px = 1)
};

struct V3 { float x, y, z; };
struct Clip4 { float x, y, z, w; };

// The box's frame for one frame: its corners in clip space, which faces are
// turned towards the camera, the edge of each axis that carries its labels
// and that axis's ticks.
struct BoxFrame {
    float b[6] = {};
    float m[16] = {};
    Clip4 corner[8] = {};
    bool front[3][2] = {};
    int label_edge[3] = {-1, -1, -1};
    std::vector<double> ticks[3];
    double step[3] = {1.0, 1.0, 1.0};
    int floor_side = 0;
    ImVec2 centre;
};

BoxFrame box_frame(const float box[6], V3 eye, const float mvp[16], ImVec2 p0, ImVec2 sz);
void draw_box_back(ImDrawList* dl, const BoxFrame& f, ImVec2 p0, ImVec2 sz, const BoxInk& ink);
void draw_box_front(ImDrawList* dl, const BoxFrame& f, ImVec2 p0, ImVec2 sz, const BoxInk& ink, std::string* labels);

}  // namespace caliper_live_views
