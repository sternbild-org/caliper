// Implements the affine transform. A determinant and a sum of squares use double precision, because they can leave the
// range of a float while each entry of the matrix is in it.
#include "runtime/interface_engine/ui_affine.h"

#include "runtime/interface_engine/ui_plane_geometry.h"

#include <cmath>

namespace caliper_ui {

Affine2D Affine2D::translation(float dx, float dy) {
    return Affine2D{1.0f, 0.0f, 0.0f, 1.0f, dx, dy};
}

Affine2D Affine2D::rotation(float radians) {
    const float cs = std::cos(radians);
    const float sn = std::sin(radians);
    return Affine2D{cs, sn, -sn, cs, 0.0f, 0.0f};
}

Affine2D Affine2D::scaling(float sx, float sy) {
    return Affine2D{sx, 0.0f, 0.0f, sy, 0.0f, 0.0f};
}

Affine2D Affine2D::multiply(const Affine2D& rhs) const {
    return Affine2D{
        a * rhs.a + c * rhs.b,
        b * rhs.a + d * rhs.b,
        a * rhs.c + c * rhs.d,
        b * rhs.c + d * rhs.d,
        a * rhs.tx + c * rhs.ty + tx,
        b * rhs.tx + d * rhs.ty + ty,
    };
}

ImVec2 Affine2D::apply(float lx, float ly) const {
    return ImVec2(a * lx + c * ly + tx, b * lx + d * ly + ty);
}

bool Affine2D::invert(Affine2D* out) const {
    const double det = static_cast<double>(a) * static_cast<double>(d) -
                       static_cast<double>(b) * static_cast<double>(c);
    if (!std::isfinite(det) || std::fabs(det) < 1e-12)
        return false;
    const double inv = 1.0 / det;
    if (out) {
        out->a = static_cast<float>(static_cast<double>(d) * inv);
        out->b = static_cast<float>(-static_cast<double>(b) * inv);
        out->c = static_cast<float>(-static_cast<double>(c) * inv);
        out->d = static_cast<float>(static_cast<double>(a) * inv);
        out->tx = static_cast<float>((static_cast<double>(c) * static_cast<double>(ty) -
                                      static_cast<double>(d) * static_cast<double>(tx)) * inv);
        out->ty = static_cast<float>((static_cast<double>(b) * static_cast<double>(tx) -
                                      static_cast<double>(a) * static_cast<double>(ty)) * inv);
        if (!std::isfinite(out->a) || !std::isfinite(out->b) ||
            !std::isfinite(out->c) || !std::isfinite(out->d) ||
            !std::isfinite(out->tx) || !std::isfinite(out->ty)) {
            return false;
        }
    }
    return true;
}

ImVec2 Affine2D::apply_inverse(float sx, float sy) const {
    Affine2D inv;
    if (!invert(&inv))
        return ImVec2(0.0f, 0.0f);
    const ImVec2 res = inv.apply(sx, sy);
    if (!is_finite_pt(res.x, res.y))
        return ImVec2(0.0f, 0.0f);
    return res;
}

float Affine2D::scale_metric() const {
    const double sum_sq =
        static_cast<double>(a) * static_cast<double>(a) +
        static_cast<double>(b) * static_cast<double>(b) +
        static_cast<double>(c) * static_cast<double>(c) +
        static_cast<double>(d) * static_cast<double>(d);
    if (!std::isfinite(sum_sq) || sum_sq <= 0.0)
        return 0.0f;
    const double m = std::sqrt(0.5 * sum_sq);
    if (!std::isfinite(m))
        return 0.0f;
    const float mf = static_cast<float>(m);
    return std::isfinite(mf) ? mf : 0.0f;
}

bool is_finite_affine(const Affine2D& m) {
    return std::isfinite(m.a) && std::isfinite(m.b) &&
           std::isfinite(m.c) && std::isfinite(m.d) &&
           std::isfinite(m.tx) && std::isfinite(m.ty);
}

}  // namespace caliper_ui
