// The hidden window accepts an empty hub before its producer starts.
// The first draw and the catalog entry mark the two sides of that start.
#include "../support/app_renderer.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"

#include <filesystem>

TEST_CASE("live identity: the app reports attachment only after the producer starts") {
    if (caliper_test::force_no_gpu())
        CALIPER_SKIP_NO_GPU("no device by request of " << std::string(caliper_env::kTestForceNoGpu));
    const auto* exe = caliper_test::app_executable();
    REQUIRE(exe != nullptr);
    hub_test::HubRunner hub;
    const auto dir = caliper_test::unique_temp_path("live-identity");
    std::filesystem::create_directories(dir / "data");
    Proc app;
    const std::string script = "patience event;page live;catalog live:heat";
    REQUIRE(app.start(exe, {"--hidden", "--url", "-", "--workspace", (dir / "ws").string()},
                      {std::string(caliper_env::kDataDir) + "=" + (dir / "data").string(),
                       std::string(caliper_env::kTestBlueprintUi) + "=" + script}, hub.url() + "\n"));
    if (!app.read_until("[ui] page live")) {
        CHECK_FALSE(caliper_test::app_renderer_ready(app.text, app.wait()));
        std::filesystem::remove_all(dir);
        return;
    }
    const auto first_draw = app.text.size();
    hub_test::FakeProducer producer("late", 42);
    REQUIRE(producer.connect(hub.url()));
    while (app.text.find("[ui] catalog live:heat") == std::string::npos) {
        REQUIRE_FALSE(producer.closed);
        REQUIRE_FALSE(app.exited());
        REQUIRE(app.text.find("[ui] stopped") == std::string::npos);
        producer.poll(0);
        app.read_some(20);
    }
    app.stop();
    CHECK(app.wait() == 0);
    std::filesystem::remove_all(dir);

    const auto attached = app.text.find("[live] attached:");
    REQUIRE(attached != std::string::npos);
    CHECK(attached >= first_draw);
    const auto identity = producer.id.script + " (pid " + std::to_string(producer.id.pid) + ")";
    CHECK(app.text.find("[live] attached: " + identity) == attached);
    CHECK(app.text.find("[live] attached:", attached + 1) == std::string::npos);
}
