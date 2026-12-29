// A view header shows the age and step of the data in the view.

#include "app/alive/freshness.h"
#include "runtime/blueprint_runtime/view_header_format.h"
#include "support/alive/time_units.h"

#include <doctest/doctest.h>

#include <cstdint>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("alive freshness: behavioral behind rule, pause freeze, header sanitization, skew, and UTC") {
    FreshnessTracker tracker;
    const std::int64_t viewer_ns = 1'765'000'100LL * kNsPerSec;
    const FreshnessRunContext run_148{true, false, 148};

    // Caught up view at run step 148: shows ONLY "step 148", empty age_text, not behind.
    tracker.observe_stamp("live_view", ViewStamp{148, viewer_ns}, viewer_ns);
    ViewFreshness f = tracker.evaluate("live_view", viewer_ns, run_148);
    CHECK(f.has_data);
    CHECK_FALSE(f.is_behind);
    CHECK(f.step == 148);
    CHECK(f.age_seconds == 0);
    CHECK(f.step_text == "step 148");
    CHECK(f.age_text.empty());
    CHECK(f.header_text == "step 148");

    // Even 24 s later, if view step == run step, it is NOT behind and shows ONLY "step 148" (zero time threshold).
    f = tracker.evaluate("live_view", viewer_ns + 24 * kNsPerSec + 900 * kNsPerMs, run_148);
    CHECK_FALSE(f.is_behind);
    CHECK(f.age_seconds == 24);
    CHECK(f.age_text.empty());
    CHECK(f.header_text == "step 148");

    // Under VictoriaMetrics 2 * interval staleness (default cadence 1 -> max gap 2),
    // trailing by 1 or 2 steps is within normal inter-sample gap and NOT behind.
    const FreshnessRunContext run_149{true, false, 149};
    const FreshnessRunContext run_150{true, false, 150};
    f = tracker.evaluate("live_view", viewer_ns, run_149);
    CHECK_FALSE(f.is_behind);
    CHECK(f.expected_cadence == 1);
    CHECK(f.step_text == "step 148");
    CHECK(f.age_text.empty());
    CHECK(f.header_text == "step 148");
    CHECK_FALSE(tracker.evaluate("live_view", viewer_ns, run_150).is_behind);

    // Once run step advances past 148 + 2 * 1 (gap = 3 > 2, even 0 s later!), view IS behind.
    const FreshnessRunContext run_151{true, false, 151};
    f = tracker.evaluate("live_view", viewer_ns, run_151);
    CHECK(f.is_behind);
    CHECK(f.step_text == "step 148");
    CHECK(f.age_text == "updated 0 s ago");
    CHECK(f.header_text == "step 148 \xC2\xB7 updated 0 s ago");

    f = tracker.evaluate("live_view", viewer_ns + 24 * kNsPerSec + 900 * kNsPerMs, run_151);
    CHECK(f.is_behind);
    CHECK(f.age_seconds == 24);
    CHECK(f.age_text == "updated 24 s ago");
    CHECK(f.header_text == "step 148 \xC2\xB7 updated 24 s ago");

    // Behind view with NO valid wall stamp: shows "step 90" without fabricated age.
    tracker.observe_stamp("step_only_view", ViewStamp{90, kStampAbsent}, viewer_ns);
    const ViewFreshness step_only = tracker.evaluate("step_only_view", viewer_ns, run_148);
    CHECK(step_only.has_data);
    CHECK(step_only.is_behind);
    CHECK(step_only.step_text == "step 90");
    CHECK(step_only.age_text.empty());
    CHECK(step_only.header_text == "step 90");

    // Pause freeze: pausing stops age growth and hides age text; resuming shifts wall stamps so pause duration
    // never inflates view age after resume.
    tracker.observe_stamp("pause_view", ViewStamp{90, viewer_ns}, viewer_ns);
    const std::int64_t t_pause = viewer_ns + 10 * kNsPerSec;
    CHECK(tracker.evaluate("pause_view", t_pause, run_148).age_seconds == 10);
    CHECK(tracker.evaluate("pause_view", t_pause, run_148).header_text == "step 90 \xC2\xB7 updated 10 s ago");

    tracker.set_run_paused(true, t_pause);
    const FreshnessRunContext paused_ctx{false, true, 148};
    const ViewFreshness during_pause = tracker.evaluate("pause_view", t_pause + 60 * kNsPerSec, paused_ctx);
    CHECK_FALSE(during_pause.is_behind);
    CHECK(during_pause.age_seconds == 10);
    CHECK(during_pause.age_text.empty());
    CHECK(during_pause.header_text == "step 90");

    // Resume 60 s later: age must resume from 10 s (NOT 70 s!).
    const std::int64_t t_resume = t_pause + 60 * kNsPerSec;
    tracker.set_run_paused(false, t_resume);
    const ViewFreshness at_resume = tracker.evaluate("pause_view", t_resume, run_148);
    CHECK(at_resume.is_behind);
    CHECK(at_resume.age_seconds == 10);
    CHECK(at_resume.header_text == "step 90 \xC2\xB7 updated 10 s ago");
    // Re-observing the unchanged stamp on the next frame must preserve the pause shift.
    tracker.observe_stamp("pause_view", ViewStamp{90, viewer_ns}, t_resume + 5 * kNsPerSec);
    const ViewFreshness after_resume = tracker.evaluate("pause_view", t_resume + 5 * kNsPerSec, run_148);
    CHECK(after_resume.age_seconds == 15);
    CHECK(after_resume.header_text == "step 90 \xC2\xB7 updated 15 s ago");

    // Positive remote clock skew (remote stamp 15 s ahead of viewer): starts at 0 s, never negative, then ages accurately.
    const std::int64_t skewed_remote_ns = viewer_ns + 15 * kNsPerSec;
    tracker.observe_stamp("remote_view", ViewStamp{77, skewed_remote_ns}, viewer_ns);
    CHECK(tracker.evaluate("remote_view", viewer_ns, run_148).age_seconds == 0);
    CHECK(tracker.format_age("remote_view", viewer_ns, run_148) == "updated 0 s ago");
    CHECK(tracker.evaluate("remote_view", viewer_ns + 7 * kNsPerSec, run_148).age_seconds == 7);
    CHECK(tracker.format_age("remote_view", viewer_ns + 7 * kNsPerSec, run_148) == "updated 7 s ago");

    // ISO-8601 UTC parsing (Z, fractional seconds, timezone offset, invalid rejection).
    const auto parsed_epoch = parse_utc_iso8601_ns("1970-01-01T00:00:10.500Z");
    REQUIRE(parsed_epoch.has_value());
    CHECK(*parsed_epoch == 10 * kNsPerSec + 500 * kNsPerMs);

    const auto parsed_offset = parse_utc_iso8601_ns("2026-12-14T10:00:00-02:00");
    const auto parsed_utc = parse_utc_iso8601_ns("2026-12-14T12:00:00Z");
    REQUIRE(parsed_offset.has_value());
    REQUIRE(parsed_utc.has_value());
    CHECK(*parsed_offset == *parsed_utc);
    CHECK_FALSE(parse_utc_iso8601_ns("not-a-timestamp").has_value());

    tracker.observe_utc("utc_view", 12, "2026-12-14T12:00:00Z", *parsed_utc + 5 * kNsPerSec);
    const ViewFreshness utc_f = tracker.evaluate("utc_view", *parsed_utc + 5 * kNsPerSec, run_148);
    CHECK(utc_f.has_data);
    CHECK(utc_f.is_behind);
    CHECK(utc_f.step == 12);
    CHECK(utc_f.age_seconds == 5);
    CHECK(utc_f.header_text == "step 12 \xC2\xB7 updated 5 s ago");

    // Multi-source panel reports the oldest bound source so one stalled input surfaces clearly.
    tracker.observe_panel_sources("probe_panel",
                                  {ViewStamp{148, viewer_ns},
                                   ViewStamp{90, viewer_ns - 24 * kNsPerSec},
                                   ViewStamp{kStampAbsent, kStampAbsent}},
                                  viewer_ns);
    const ViewFreshness panel_f = tracker.evaluate("probe_panel", viewer_ns, run_148);
    CHECK(panel_f.has_data);
    CHECK(panel_f.is_behind);
    CHECK(panel_f.step == 90);
    CHECK(panel_f.age_seconds == 24);
    CHECK(panel_f.step_text == "step 90");
    CHECK(panel_f.age_text == "updated 24 s ago");
    CHECK(panel_f.header_text == "step 90 \xC2\xB7 updated 24 s ago");

    // Internal source ID sanitization for view headers.
    CHECK(sanitize_view_header_info("live:probe_grid").empty());
    CHECK(sanitize_view_header_info("live:model \xC2\xB7 64 pts") == "64 pts");
    CHECK(sanitize_view_header_info("64 pts \xC2\xB7 live:model") == "64 pts");
    CHECK(sanitize_view_header_info("A \xC2\xB7 metric:loss \xC2\xB7 run:r1 \xC2\xB7 eval:e1 \xC2\xB7 data:d1 \xC2\xB7 B") ==
          "A \xC2\xB7 B");
    CHECK(sanitize_view_header_info("MNIST embeddings") == "MNIST embeddings");
}
