// The start screen's Event Log (src/app/pages/landing_screen.h): the newest
// event at the status bar's left, and the window that a click on it opens,
// headless with no GPU.
#include <doctest/doctest.h>

#include <caliper/services/metrics_v1.h>

#include "../../../../tests/support/headless_landing_ui.h"
#include "../../../../tests/support/test_temp.h"
#include "app/pages/landing_screen.h"
#include "protocol/base/app_paths.h"
#include "runtime/instrument_host/host_services.h"

#include <filesystem>

TEST_CASE("Home reports failed store opens once and then shows the next event") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto draw = [&] { screen.draw(ctx); };
    screen.log("scanned", "instruments");

    // A directory at the database path prevents an open without a file lock.
    const auto root = caliper_test::unique_temp_path("home-stores");
    std::filesystem::create_directories(root / "metrics.duckdb");
    caliper::set_app_data_dir_override(root.string());
    caliper_host::services_init();
    struct Shutdown {
        std::filesystem::path root;
        ~Shutdown() {
            caliper_host::services_shutdown();
            caliper::set_app_data_dir_override({});
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    } shutdown{root};

    log_unavailable_stores(screen, caliper_host::store_errors());
    ui.frame(draw);
    CHECK(screen.status_event() == "Stores Unavailable  Metrics");
    CHECK(screen.log_size() == 2);

    const auto* metrics = static_cast<const CaliperMetricsV1*>(caliper_host::services_get(CALIPER_METRICS_V1));
    REQUIRE(metrics);
    const auto run = metrics->begin_run("probe", "unavailable");
    CHECK(run == 0);
    metrics->scalar(run, "loss", 0, 1.0);
    metrics->end_run(run);
    ui.frame(draw);
    CHECK(screen.log_size() == 2);
    screen.log("launch", "Probe");
    ui.frame(draw);
    CHECK(screen.status_event() == "launch  Probe");
    CHECK(screen.log_size() == 3);
}

TEST_CASE("Home groups unavailable stores and leaves a successful scan alone") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto draw = [&] { screen.draw(ctx); };
    screen.log("scanned", "instruments");
    log_unavailable_stores(screen, {});
    ui.frame(draw);
    CHECK(screen.status_event() == "scanned  instruments");
    CHECK(screen.log_size() == 1);

    log_unavailable_stores(screen, {"metrics", "artifact", "data"});
    ui.frame(draw);
    CHECK(screen.status_event() == "Stores Unavailable  Metrics, Artifacts, Data");
    CHECK(screen.log_size() == 2);
}

TEST_CASE("landing screen: the status bar shows the newest event, and a click on it opens and closes the Event Log") {
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    auto draw = [&] { landing.draw(ctx); };
    float r[4] = {};
    for (int i = 0; i < 3; ++i) ui.frame(draw);
    // Nothing to show yet: the place reads "Event Log" and opens the window.
    CHECK(landing.status_event().empty());
    REQUIRE(landing.item_rect("status:event", r));
    landing.log("scanned", "instruments", "2 found");
    landing.log("launch failed", "Probe", "the library did not load");
    for (int i = 0; i < 2; ++i) ui.frame(draw);
    REQUIRE(landing.item_rect("status:event", r));
    CHECK_FALSE(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.click_center(r, draw);
    ui.frame(draw);
    REQUIRE(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.click_center(r, draw);
    ui.frame(draw);
    CHECK_FALSE(landing.item_rect("event-log", r));
}

TEST_CASE("landing screen: the status bar skips the person's own navigation, which the Event Log keeps") {
    HeadlessLandingUi ui;
    LandingScreen landing;
    LandingScreen::Context ctx;
    ctx.renderer_name = "metal";
    auto draw = [&] { landing.draw(ctx); };
    float r[4] = {};
    // Only the person's own actions: the bar shows no entry, and its "Event
    // Log" opens the window, which lists them.
    landing.log_own("open", "Attention Map", "blueprint");
    landing.log_own("home", "Attention Map");
    for (int i = 0; i < 2; ++i) ui.frame(draw);
    CHECK(landing.status_event().empty());
    CHECK(landing.log_size() == 2);
    REQUIRE(landing.item_rect("status:event", r));
    ui.click_center(r, draw);
    ui.frame(draw);
    CHECK(landing.item_rect("event-log", r));
    REQUIRE(landing.item_rect("status:event", r));
    ui.click_center(r, draw);
    ui.frame(draw);
    CHECK_FALSE(landing.item_rect("event-log", r));
    // An event before them shows, and the navigation after it does not hide it.
    landing.log("saved", "run-42");
    landing.log_own("open", "Run 42", "blueprint");
    landing.log_own("home", "Run 42");
    for (int i = 0; i < 2; ++i) ui.frame(draw);
    CHECK(landing.status_event() == "saved  run-42");
    REQUIRE(landing.item_rect("status:event", r));
    CHECK(landing.log_size() == 5);
}
