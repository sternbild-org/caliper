// Points, segments and polygons of the plane: the vector operations, distances, areas and inside tests that the
// vector components share.
//
// No transform, no tessellation and no draw call belongs here. A polygon is a list of points, and its last point
// joins its first point. The Y axis points down, thus a positive area or a positive cross product means clockwise on
// the screen. The products use double precision, because a product of two screen coordinates loses bits in a float.
//
// The functions keep no state, thus each thread can call them. A polygon with less than three points has no area and
// contains no point, and a triangle with no area or with a value that is not finite contains no point.
#pragma once

#include <imgui.h>

#include <vector>

namespace caliper_ui {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kHalfPi = kPi / 2.0f;
inline constexpr float kTwoPi = 6.28318530717958647692f;
inline constexpr double kTwoPiD = 6.28318530717958647692;
inline constexpr double kQuarterPiD = 0.78539816339744830962;

bool is_finite_pt(float x, float y);

// The operations on single points are constant expressions, thus the compiler can expand them in each loop over the
// points of a path.
constexpr ImVec2 vec_add(ImVec2 a, ImVec2 b) {
    return ImVec2(a.x + b.x, a.y + b.y);
}

constexpr ImVec2 vec_sub(ImVec2 a, ImVec2 b) {
    return ImVec2(a.x - b.x, a.y - b.y);
}

constexpr ImVec2 vec_mul(ImVec2 a, float s) {
    return ImVec2(a.x * s, a.y * s);
}

constexpr ImVec2 vec_mid(ImVec2 a, ImVec2 b) {
    const double mx = 0.5 * (static_cast<double>(a.x) + static_cast<double>(b.x));
    const double my = 0.5 * (static_cast<double>(a.y) + static_cast<double>(b.y));
    return ImVec2(static_cast<float>(mx), static_cast<float>(my));
}

constexpr float dot2(ImVec2 a, ImVec2 b) {
    return a.x * b.x + a.y * b.y;
}

// Twice the area of the triangle a, b, c. The sign gives the direction of the turn at b.
constexpr double cross2d(ImVec2 a, ImVec2 b, ImVec2 c) {
    return (static_cast<double>(b.x) - a.x) * (static_cast<double>(c.y) - a.y) -
           (static_cast<double>(b.y) - a.y) * (static_cast<double>(c.x) - a.x);
}

constexpr double dist_sq_d(ImVec2 a, ImVec2 b) {
    const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
    return dx * dx + dy * dy;
}

double point_segment_dist_sq_d(ImVec2 p, ImVec2 a, ImVec2 b);

// `eps` is the tolerance of each edge test. The order of a, b and c has no effect.
bool point_in_triangle_unoriented(ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c, double eps = 1e-7);
bool point_in_polygon_evenodd(ImVec2 p, const std::vector<ImVec2>& poly);
// Twice the area of the polygon, with the sign of its direction.
double signed_area_2(const std::vector<ImVec2>& poly);

}  // namespace caliper_ui
