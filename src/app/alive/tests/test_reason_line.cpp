// The cover reports which data or programs a view needs.

#include "app/alive/reason_line.h"

#include <doctest/doctest.h>

#include <limits>

using namespace caliper_alive;

TEST_CASE("alive reason lines: real integer counts, indeterminate fallback, and all-at-once reveal") {
    ReasonLineInput in;
    in.total_pieces = 8;
    in.compiled_pieces = 3;
    ViewGateStatus g = evaluate_view_reason(in);
    CHECK(g.covered);
    CHECK(g.reason_line == "compiling 5 pieces");
    REQUIRE(g.progress_01.has_value());
    CHECK_FALSE(g.indeterminate());
    CHECK(*g.progress_01 == doctest::Approx(3.0f / 8.0f));

    // GPU programs without a total count -> indeterminate.
    in.compiled_pieces = 8;
    in.installing_gpu_programs = 2;
    g = evaluate_view_reason(in);
    CHECK(g.covered);
    CHECK(g.reason_line == "installing GPU programs");
    CHECK(g.indeterminate());

    // GPU programs with real counts -> exact fraction.
    in.gpu_programs_installed = 2;
    in.gpu_programs_total = 4;
    g = evaluate_view_reason(in);
    CHECK(g.covered);
    CHECK(g.reason_line == "installing GPU programs");
    REQUIRE(g.progress_01.has_value());
    CHECK(*g.progress_01 == doctest::Approx(0.5f));

    // Waiting for step without current_step -> indeterminate.
    in.installing_gpu_programs = 0;
    in.gpu_programs_installed = 4;
    in.pending_sources = {"live:probe_images"};
    in.target_step = 20;
    g = evaluate_view_reason(in);
    CHECK(g.covered);
    CHECK(g.reason_line == "waiting for probe images, step 20");
    CHECK(g.indeterminate());

    // Waiting for step with real wait_start_step and current_step -> exact fraction.
    in.wait_start_step = 0;
    in.current_step = 16;
    g = evaluate_view_reason(in);
    CHECK(g.covered);
    CHECK(g.reason_line == "waiting for probe images, step 20");
    REQUIRE(g.progress_01.has_value());
    CHECK(*g.progress_01 == doctest::Approx(0.8f));

    // Stages without counts are always indeterminate.
    ReasonLineInput py_in;
    py_in.starting_python = true;
    CHECK(evaluate_view_reason(py_in).indeterminate());

    ReasonLineInput up_in;
    up_in.uploading_gpu = true;
    CHECK(evaluate_view_reason(up_in).indeterminate());

    ReasonLineInput rf_in;
    rf_in.rendering_first_frame = true;
    CHECK(evaluate_view_reason(rf_in).indeterminate());

    in.pending_sources.clear();
    CHECK(evaluate_view_reason(in).reason_line == "waiting for step 20");
    CHECK(evaluate_view_reason(rf_in).reason_line == "rendering first frame");
    in.target_step.reset();
    in.current_step.reset();
    g = evaluate_view_reason(in);
    CHECK_FALSE(g.covered);
    CHECK(g.reason_line.empty());
    CHECK(g.indeterminate());

    // Negative total_pieces must not overflow signed arithmetic.
    ReasonLineInput neg_in;
    neg_in.total_pieces = std::numeric_limits<int>::min();
    neg_in.compiled_pieces = 5;
    neg_in.installing_gpu_programs = 1;
    g = evaluate_view_reason(neg_in);
    CHECK(g.covered);
    CHECK(g.reason_line == "installing GPU programs");
    CHECK(g.indeterminate());
}
