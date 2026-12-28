// Tab activity tracks new data and lost snapshots for each source.

#include "app/alive/tab_activity.h"
#include "compute/live/live_source.h"

#include <doctest/doctest.h>

#include <string>

using namespace caliper_alive;

TEST_CASE("alive tab activity: the data version of a tab counts its arrivals, and its #351 snapshot loss persists") {
    TabActivityTracker tracker;
    tracker.bind_tab_sources("tab_occ", {"live:occlusion_map"});
    tracker.bind_tab_sources("tab_str", {"live:stroke_grid"});
    const auto version = [&](const char* tab) { return tracker.activity(tab).data_version; };

    // The data that a source has at the first look is no arrival.
    tracker.observe_source_revision("live:occlusion_map", 1);
    tracker.observe_source_revision("live:stroke_grid", 1);
    CHECK(version("tab_occ") == 0);
    CHECK(version("tab_str") == 0);
    CHECK(version("tab_none") == 0);

    tracker.observe_source_revision("live:occlusion_map", 4);
    const auto arrived = version("tab_occ");
    CHECK(arrived > 0);
    CHECK(version("tab_str") == 0);
    tracker.observe_source_revision("live:occlusion_map", 4);
    CHECK(version("tab_occ") == arrived);
    tracker.observe_source_revision("live:occlusion_map", 5);
    CHECK(version("tab_occ") > arrived);

    // #351 SnapshotLoss on a bound source formats with humanized name and step (never raw live: or seq N).
    caliper_live::SnapshotLoss loss{};
    loss.sub = 2;
    loss.seq = 42;
    tracker.observe_source_loss(loss_report_from_snapshot_loss("live:stroke_grid", loss, 0, 142));

    const TabActivity lost = tracker.activity("tab_str");
    CHECK(lost.lost_events == 1);
    CHECK(lost.data_version == 0);
    CHECK(lost.loss == "Snapshots lost on Stroke Grid at step 142");
    CHECK(lost.loss.find("seq ") == std::string::npos);
    CHECK(lost.loss.find("live:") == std::string::npos);
    tracker.observe_source_loss(loss_report_from_snapshot_loss("live:stroke_grid", loss, 0, 143));
    CHECK(tracker.activity("tab_str").lost_events == 1);
    CHECK(tracker.activity("tab_str").loss == lost.loss);

    // Explicit dropped_count + step formats honestly without seq N or live:.
    SourceLossReport drop_rep;
    drop_rep.source_key = "live:occlusion_map";
    drop_rep.dropped_count = 3;
    drop_rep.loss_seq = 9;
    drop_rep.at_step = 148;
    tracker.observe_source_loss(drop_rep);
    CHECK(tracker.activity("tab_occ").lost_events == 3);
    CHECK(tracker.activity("tab_occ").loss == "3 snapshots lost on Occlusion Map (step 148)");

    // Singular dropped_count without step, and bare loss without count or step.
    TabActivityTracker fmt_tracker;
    fmt_tracker.bind_tab_sources("t1", {"live:probe_grid"});
    fmt_tracker.bind_tab_sources("t2", {"live:stroke_grid"});
    fmt_tracker.observe_source_loss(loss_report_from_snapshot_loss("live:probe_grid", loss, 1));
    CHECK(fmt_tracker.activity("t1").loss == "1 snapshot lost on Probe Grid");
    fmt_tracker.observe_source_loss(loss_report_from_snapshot_loss("live:stroke_grid", loss));
    CHECK(fmt_tracker.activity("t2").loss == "Snapshots lost on Stroke Grid");

    // A new run starts with no arrival and no loss, and its first data is the first look again.
    tracker.reset_run_epoch();
    CHECK(tracker.activity("tab_str").loss.empty());
    CHECK(tracker.activity("tab_occ").loss.empty());
    CHECK(version("tab_occ") == 0);
    tracker.observe_source_revision("live:occlusion_map", 1);
    CHECK(version("tab_occ") == 0);

    // A tab that gets another source keeps the arrivals of its first one, and the source brings no old data.
    tracker.observe_source_revision("live:aux_map", 1);
    tracker.observe_source_revision("live:aux_map", 9);
    tracker.observe_source_revision("live:occlusion_map", 7);
    const auto before = version("tab_occ");
    CHECK(before > 0);
    tracker.bind_tab_sources("tab_occ", {"live:occlusion_map", "live:aux_map"});
    CHECK(version("tab_occ") == before);

    SourceLossReport rebind_loss;
    rebind_loss.source_key = "live:occlusion_map";
    rebind_loss.loss_seq = 55;
    rebind_loss.dropped_count = 2;
    tracker.observe_source_loss(rebind_loss);
    REQUIRE(tracker.activity("tab_occ").lost_events == 2);

    // The arrivals and the losses of a source go with it.
    tracker.bind_tab_sources("tab_occ", {"live:aux_map"});
    const TabActivity rebound = tracker.activity("tab_occ");
    CHECK(rebound.data_version == 0);
    CHECK(rebound.lost_events == 0);
    CHECK(rebound.loss.empty());
}
