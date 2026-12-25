// Keep one run command on the frame thread with the real viewer and a
// private link on stdin. The headless cases check the command results.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../support/gpu_skip.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"

CALIPER_GPU_TEST_MAIN()

TEST_CASE("the hidden viewer uses a private stream link without printing it") {
    using namespace hub_test;
    HubOptions options;
    options.allow_control = true;
    HubRunner hub(options);
    World world;
    auto caps = kProducer31;
    caps.push_back(CALIPER_NET_CAP_TEXT_PARAMS);
    auto script = producer(world, hub, "clp-app", 1, 1, caps);
    // A text parameter can repeat the private token in the control log.
    script->send_controls(CALIPER_NET_RUN_RUNNING, 0.001, 0, kToken);
    sync(world, *script);

    const char* exe = std::getenv(caliper_env::kTestCaliperExe);
    REQUIRE(exe);
    const auto dir = caliper_test::unique_temp_path("caliper-live-controls");
    std::filesystem::create_directories(dir / "data");
    std::filesystem::create_directories(dir / "user");
    const std::string link = "http://127.0.0.1:" + std::to_string(hub.port()) +
                             "/private_path_fixture?token=" + kToken + "&session=clp-app\r\n";
    Proc app;
    REQUIRE(app.start(exe, {"--hidden", "--url", "-", "--api", "--api-port", "0"},
                      {std::string(caliper_env::kDataDir) + "=" + (dir / "data").string(),
                       std::string(caliper_env::kUserInstrumentsDir) + "=" + (dir / "user").string(),
                       std::string(caliper_env::kTestUi) + "=state running;press pause;state paused;press no-such-control"},
                      link));
    auto shown = [&](const std::string& line) { return app.text.find(line) != std::string::npos; };
    bool answered = false;
    world.until([&] {
        app.read_some(0);
        if (app.eof || app.exited() || shown("[ui] stopped") || shown("[ui] done")) return true;
        if (!script->controls_in.empty() && !answered) {
            if (script->controls_in.front().op != CALIPER_NET_OP_PAUSE) return true;
            script->send_controls(CALIPER_NET_RUN_PAUSED, 0.001, 1, kToken);
            answered = true;
        }
        return script->closed;
    });
    app.stop();
    const int code = app.wait();
    std::filesystem::remove_all(dir);
    CHECK_FALSE(shown(kToken));
    CHECK_FALSE(shown("private_path_fixture"));
    const auto renderer = caliper_test::app_renderer_start(app.text, code, "metal");
    if (renderer == caliper_test::AppRendererStart::no_device) CALIPER_SKIP_NO_GPU("No Metal device");
    REQUIRE_MESSAGE(renderer == caliper_test::AppRendererStart::started, app.text);
    CHECK(shown("[live] control update (private)"));
    CHECK_MESSAGE(code == 0, app.text);
    CHECK(answered);
    CHECK(script->controls_in.size() == 1);
    // A live stream is not open work, thus the last step ends on the live page.
    CHECK_MESSAGE(shown("[ui] stopped: press no-such-control: the live page has no such control, and the app has no "
                        "open work. It has "), app.text);
}
