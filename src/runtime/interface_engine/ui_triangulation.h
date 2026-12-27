// The triangulation of a filled path: it cleans a contour, finds which contour contains another one, joins a hole to
// its outer contour and cuts the result into triangles.
//
// The fill rule, the colors and the anti-aliased edge do not belong here. A contour is a polygon of ui_plane_geometry.h.
// An outer contour runs clockwise on the screen (positive area) and a hole runs counterclockwise (negative area).
//
// The functions keep no state, thus each thread can call them. No contour is an error: a contour with no area gives an
// empty result, and a contour that intersects itself gives triangles that can overlap. The search for an ear has a
// budget of tests, and after it the rest of the contour becomes a fan, thus the work stays in proportion to the points.
#pragma once

#include <imgui.h>

#include <cstddef>
#include <vector>

namespace caliper_ui {

// The positions of the three corners in the contour, in clockwise order.
struct TriIndex {
    std::size_t i0;
    std::size_t i1;
    std::size_t i2;
};

// Contours can share points and edges, thus a point of `inner` that is not on the boundary of `outer` decides.
bool contour_inside_contour(const std::vector<ImVec2>& inner, const std::vector<ImVec2>& outer);

// Removes values that are not finite, equal neighbors and points inside a straight edge. The result is empty when no
// area remains.
std::vector<ImVec2> clean_contour_for_fill(const std::vector<ImVec2>& raw);

// Bridges a CCW hole contour into a CW outer contour from the rightmost point of the hole. Returns false and leaves
// `outer` as it was when no edge of `outer` stands to the right of that point.
bool bridge_hole_into_outer(std::vector<ImVec2>& outer, const std::vector<ImVec2>& hole);

// Appends the triangles of one CW contour to `out_tris`.
void triangulate_simple_cw(const std::vector<ImVec2>& poly, std::vector<TriIndex>& out_tris);

}  // namespace caliper_ui
