// A view dump marks a completed poll even if the Viewer omits the control log.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../support/gpu_skip.h"
#include "../support/net_hub.h"
#include "../support/platform/test_proc_posix.h"
#include "../support/test_temp.h"

#import <Metal/Metal.h>

CALIPER_GPU_TEST_MAIN()

TEST_CASE("Caliper Viewer keeps no file of a view dump that fails at the close") {
    using namespace hub_test;
    if (caliper_test::force_no_gpu() || !MTLCreateSystemDefaultDevice()) CALIPER_SKIP_NO_GPU("no Metal device");
    const char* exe = std::getenv(caliper_env::kTestViewerExe);
    REQUIRE(exe);
    HubRunner hub;
    World world;
    auto script = producer(world, hub, "clp-late", 1, 1, kProducer31);
    const auto dir = caliper_test::unique_temp_path("caliper-viewer-late");
    std::filesystem::create_directories(dir);
    Proc child;
    {
        // The Viewer inherits the limit. Two values are below it, and the text of the .json file is not.
        const caliper_test::FileSizeLimit limit(40);
        REQUIRE(child.start(exe, {"--headless", "--url", "-", "--dump-dir", dir.string()},
                            {std::string(caliper_env::kDataDir) + "=" + dir.string()}, hub.url() + "\n"));
    }
    auto until = [&](auto ready) {
        world.until([&] {
            child.read_some(0);
            return child.exited() || script->closed || ready();
        });
        REQUIRE_FALSE(child.exited());
        REQUIRE_FALSE(script->closed);
    };
    until([&] { return !script->subs_of("loss").empty(); });
    const auto values = dir / "loss.f32";
    script->append({1.0f});
    until([&] { return std::filesystem::exists(values); });
    // The next file of values comes after the end of the first dump.
    std::filesystem::remove(values);
    script->append({0.5f});
    until([&] { return std::filesystem::exists(values); });
    CHECK_FALSE(std::filesystem::exists(dir / "loss.json"));
    child.stop();
    CHECK(child.wait() == 0);
    CHECK_FALSE(std::filesystem::exists(dir / "loss.json"));
    CHECK_FALSE(std::filesystem::exists(dir / "loss.json.tmp"));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Caliper Viewer reports each control change once in stream order") {
    using namespace hub_test;
    if (caliper_test::force_no_gpu() || !MTLCreateSystemDefaultDevice()) CALIPER_SKIP_NO_GPU("no Metal device");
    const char* exe = std::getenv(caliper_env::kTestViewerExe);
    REQUIRE(exe);
    HubRunner hub;
    World world;
    auto caps = kProducer31;
    caps.push_back(CALIPER_NET_CAP_TEXT_PARAMS);
    auto script = producer(world, hub, "clp-log", 1, 1, caps);
    script->send_controls(CALIPER_NET_RUN_RUNNING, 0.001);
    sync(world, *script);

    const auto dir = caliper_test::unique_temp_path("caliper-viewer-log");
    std::filesystem::create_directories(dir);
    Proc child;
    REQUIRE(child.start(exe, {"--headless", "--url", "-", "--dump-dir", dir.string()},
                        {std::string(caliper_env::kDataDir) + "=" + dir.string()}, hub.url() + "\n"));
    auto until = [&](auto ready) {
        world.until([&] {
            child.read_some(0);
            return child.exited() || script->closed || ready();
        });
        REQUIRE_FALSE(child.exited());
        REQUIRE_FALSE(script->closed);
    };
    until([&] { return !script->subs_of("loss").empty() && !script->subs_of("heat").empty(); });
    const auto loss = dir / "loss.json";
    script->append({1.0f});
    until([&] { return std::filesystem::exists(loss); });

    script->send_controls(CALIPER_NET_RUN_PAUSED, 0.02, 165, kToken);
    sync(world, *script);
    script->snapshot(1.0f);
    until([&] { return std::filesystem::exists(dir / "heat.json"); });
    // A later poll without a control change must not repeat the lines.
    std::filesystem::remove(loss);
    script->append({0.5f});
    until([&] { return std::filesystem::exists(loss); });
    child.stop();
    CHECK(child.wait() == 0);
    std::filesystem::remove_all(dir);

    const auto& log = child.text;
    CHECK(log.find(kToken) == std::string::npos);
    const std::string changes = "[live] run paused at step 165\n[live] param lr = 0.02\n"
                                "[live] control update (private)\n";
    REQUIRE(log.find(changes) != std::string::npos);
    CHECK(log.find("[live] run paused") == log.rfind("[live] run paused"));
    CHECK(log.find("[live] param lr = 0.02") == log.rfind("[live] param lr = 0.02"));
    CHECK(log.find("[live] control update (private)") == log.rfind("[live] control update (private)"));
}
