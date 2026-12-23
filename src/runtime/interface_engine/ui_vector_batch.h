// The triangles of a canvas that wait for its draw list, and the counts of all triangles that the batch gave to the list.
//
// No shape and no clip belongs here. The tessellation of a shape and the vector surface push triangles with corners in
// screen pixels, and the surface keeps the clip.
//
// The batch owns its vertices, its indices and its counts. It borrows the draw list from `begin` to `end`. One batch
// belongs to one vector surface and runs on the thread of that surface. The surface guards it with its thread role.
//
// No operation fails. The batch drops a shape with a corner that is not finite, and it drops triangles that the list
// cannot address. The counts leave them out.
#pragma once

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace caliper_ui {

class TriangleBatch {
public:
    struct Counts {
        std::size_t vertices = 0;
        std::size_t triangles = 0;
    };

    TriangleBatch() = default;
    TriangleBatch(const TriangleBatch&) = delete;
    TriangleBatch& operator=(const TriangleBatch&) = delete;

    // Starts with no triangles and counts of zero.
    void begin(ImDrawList* list);
    // Gives the waiting triangles to the list. A list with 16-bit indices and no vertex offset refuses vertices above
    // 65535. The batch then drops the triangles and does not count them.
    void flush();
    // Drops the waiting triangles and gives the list back. The counts stay readable.
    void end();
    // Drops the waiting triangles and sets the counts of an earlier moment.
    void rewind(const Counts& counts);

    ImDrawList* draw_list() const { return list_; }
    const Counts& counts() const { return counts_; }

    // The texture coordinate of a solid color, and the width of an anti-aliased edge in pixels.
    ImVec2 white_uv() const;
    float fringe_scale() const;

    // Each shape with a corner that is not finite is dropped. A full batch flushes before it takes the next shape.
    void push_tri(
        ImVec2 p0,
        ImU32 c0,
        ImVec2 p1,
        ImU32 c1,
        ImVec2 p2,
        ImU32 c2,
        ImVec2 uv);
    void push_quad(
        ImVec2 p0,
        ImU32 c0,
        ImVec2 p1,
        ImU32 c1,
        ImVec2 p2,
        ImU32 c2,
        ImVec2 p3,
        ImU32 c3,
        ImVec2 uv);
    void push_textured_quad(
        ImVec2 p0,
        ImVec2 uv0,
        ImVec2 p1,
        ImVec2 uv1,
        ImVec2 p2,
        ImVec2 uv2,
        ImVec2 p3,
        ImVec2 uv3,
        ImU32 col);

private:
    void drop_waiting();

    ImDrawList* list_ = nullptr;
    std::vector<ImDrawVert> vertices_;
    std::vector<std::uint16_t> indices_;
    Counts counts_;
};

}  // namespace caliper_ui
