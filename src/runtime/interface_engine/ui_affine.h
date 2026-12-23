// An affine transform of the plane, which maps a point of a piece to a point of the screen.
//
// The stack of transforms and the pointer do not belong here. The vector surface owns them.
//
// A transform is a value with no owner, thus each thread can use its own. A transform with a determinant near zero or
// with a value that is not finite has no inverse: `invert` returns false and `apply_inverse` returns the point (0, 0).
#pragma once

#include <imgui.h>

namespace caliper_ui {

// 2-D affine matrix mapping local (x, y) to screen (a*x + c*y + tx, b*x + d*y + ty).
struct Affine2D {
    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    float tx = 0.0f;
    float ty = 0.0f;

    static Affine2D translation(float dx, float dy);
    static Affine2D rotation(float radians);
    static Affine2D scaling(float sx, float sy);

    Affine2D multiply(const Affine2D& rhs) const;
    ImVec2 apply(float lx, float ly) const;
    bool invert(Affine2D* out) const;
    ImVec2 apply_inverse(float sx, float sy) const;
    float scale_metric() const;
};

bool is_finite_affine(const Affine2D& m);

}  // namespace caliper_ui
