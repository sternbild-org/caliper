#include "runtime/interface_engine/ui_affine.h"

#include <doctest/doctest.h>

#include <initializer_list>
#include <limits>

TEST_CASE("ui_affine: a product applies its right side first, and the inverse returns the point") {
    using caliper_ui::Affine2D;
    // The scale runs first, thus the translation keeps its length.
    const Affine2D m = Affine2D::translation(10.0f, 20.0f).multiply(Affine2D::scaling(2.0f, 4.0f));
    const ImVec2 screen = m.apply(3.0f, 5.0f);
    CHECK(screen.x == 16.0f);
    CHECK(screen.y == 40.0f);
    const ImVec2 local = m.apply_inverse(screen.x, screen.y);
    CHECK(local.x == 3.0f);
    CHECK(local.y == 5.0f);

    // A quarter turn takes the X axis to the Y axis, which points down.
    const ImVec2 turned = Affine2D::rotation(1.57079632679489661923f).apply(1.0f, 0.0f);
    CHECK(turned.x == doctest::Approx(0.0f));
    CHECK(turned.y == doctest::Approx(1.0f));
}

TEST_CASE("ui_affine: a transform with no inverse says so") {
    using caliper_ui::Affine2D;
    const float inf = std::numeric_limits<float>::infinity();
    for (const Affine2D& m : {Affine2D::scaling(0.0f, 0.0f), Affine2D{1.0f, 2.0f, 2.0f, 4.0f, 0.0f, 0.0f},
                              Affine2D::scaling(inf, 1.0f), Affine2D::translation(inf, 0.0f)}) {
        Affine2D inverse;
        CHECK_FALSE(m.invert(&inverse));
        const ImVec2 point = m.apply_inverse(98.0f, 80.0f);
        CHECK(point.x == 0.0f);
        CHECK(point.y == 0.0f);
    }
    CHECK_FALSE(caliper_ui::is_finite_affine(Affine2D::translation(inf, 0.0f)));
    CHECK(caliper_ui::is_finite_affine(Affine2D::scaling(0.0f, 0.0f)));
}

TEST_CASE("ui_affine: the scale metric is the mean scale, and a value out of the range of a float gives zero") {
    using caliper_ui::Affine2D;
    CHECK(Affine2D::scaling(3.0f, 3.0f).scale_metric() == 3.0f);
    CHECK(Affine2D::rotation(0.7f).scale_metric() == doctest::Approx(1.0f));
    CHECK(Affine2D{3.4e38f, 3.4e38f, 3.4e38f, 3.4e38f, 0.0f, 0.0f}.scale_metric() == 0.0f);
}
