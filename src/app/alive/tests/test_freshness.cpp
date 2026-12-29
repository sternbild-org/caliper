// The tracker compares an evaluation with the checkpoint that requested it.

#include "app/alive/freshness.h"
#include "support/alive/time_units.h"

#include <doctest/doctest.h>

#include <cstdint>

using namespace caliper_alive;
using namespace alive_test;

TEST_CASE("alive freshness: active evaluation compares control checkpoints") {
    FreshnessTracker tracker;
    const std::int64_t wall = kNsPerSec;
    tracker.observe_stamp("reply", ViewStamp{7, wall}, wall);
    tracker.observe_stamp("periodic", ViewStamp{7, wall}, wall);
    tracker.set_source_rhythm("reply", {SourceUpdateKind::on_demand, 1, true, 7});
    FreshnessRunContext run{true, false, 9, 7};
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
    run.checkpoint_step = 9;
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
    run.checkpoint_step = 10;
    CHECK(tracker.evaluate("reply", wall, run).is_behind);
    CHECK_FALSE(tracker.evaluate("periodic", wall, run).is_behind);
    run.run_paused = true;
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
    run.run_paused = false;
    run.checkpoint_step.reset();
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
    run.checkpoint_step = 10;
    tracker.set_source_rhythm("reply", {SourceUpdateKind::on_demand, 1, true, kStampAbsent});
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
    tracker.set_source_rhythm("reply", {SourceUpdateKind::on_demand, 1, false, 7});
    CHECK_FALSE(tracker.evaluate("reply", wall, run).is_behind);
}
