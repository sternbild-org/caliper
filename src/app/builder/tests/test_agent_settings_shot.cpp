// caliper-agent-settings-shot as a process: the named states of the settings in its JSON report and the size of each PNG.
#include "support/gpu_skip.h"
#include "support/settings_files.h"

#include <core/platform/subprocess.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <filesystem>
#include <string>

using namespace settings_test;
namespace acp = caliper_builder::acp;
using nlohmann::json;

TEST_SUITE_BEGIN("gpu");

TEST_CASE("agent settings: caliper-agent-settings-shot draws the Claude preset and a saved key") {
    const std::string dir = tmp_dir("shot");
    for (const std::string scenario : {"claude", "key-set"}) {
        CAPTURE(scenario);
        acp::SpawnOptions o;
        const std::string file = (fs::path(dir) / (scenario + ".png")).string();
        o.argv = {CALIPER_AGENT_SETTINGS_SHOT_EXE, "--scenario", scenario, "--out", file, "--data-dir",
                  (fs::path(dir) / scenario).string(), "--size", "960x600"};
        o.env = {{"CALIPER_AGENT_OFFLINE", "1"}};
        acp::RunLimits limits;
        limits.timeout_ms = 120000;
        const acp::RunResult run = acp::run_process(o, limits);
        if (run.out.empty() && run.err.find("cannot draw offscreen") != std::string::npos)
            CALIPER_SKIP_NO_GPU("no offscreen canvas");
        REQUIRE_MESSAGE(run.status.success(), run.err);
        const json j = json::parse(run.out);
        CHECK(j["key"] == (scenario == "key-set" ? "set" : "not set"));
        CHECK(run.out.find("TESTONLY") == std::string::npos);
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load(file.c_str(), &w, &h, &n, 4);
        REQUIRE(px != nullptr);
        CHECK(w == 960);
        CHECK(h == 600);
        stbi_image_free(px);
    }
}

TEST_CASE("agent settings: caliper-agent-settings-shot draws the cache note of a raised context length") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("caliper_agent_settings_gpu: the cache note's shot is not run: no CALIPER_BUILDER_TEST_PYTHON");
        return;
    }
    const std::string dir = tmp_dir("shot-cache");
    const std::string file = (fs::path(dir) / "large-cache.png").string();
    acp::SpawnOptions o;
    o.argv = {CALIPER_AGENT_SETTINGS_SHOT_EXE, "--scenario", "large-cache", "--out", file, "--data-dir",
              (fs::path(dir) / "data").string(), "--size", "1440x900", "--python", python, "--agent-dir",
              std::string(CALIPER_TEST_SOURCE_ROOT) + "/src/agent/sidecar"};
    o.env = {{"CALIPER_AGENT_OFFLINE", "1"}};
    acp::RunLimits limits;
    limits.timeout_ms = 240000;
    const acp::RunResult run = acp::run_process(o, limits);
    if (run.out.empty() && run.err.find("cannot draw offscreen") != std::string::npos)
        CALIPER_SKIP_NO_GPU("no offscreen canvas");
    REQUIRE_MESSAGE(run.status.success(), run.err);
    const json j = json::parse(run.out);
    CHECK(j["cache_note"] == "Context cache about 18 GB");
    bool shown = false;
    for (const auto& t : j["shown"]) shown = shown || t == "Context cache about 18 GB";
    CHECK(shown);
    int w = 0, h = 0, n = 0;
    unsigned char* px = stbi_load(file.c_str(), &w, &h, &n, 4);
    REQUIRE(px != nullptr);
    CHECK(w == 1440);
    CHECK(h == 900);
    stbi_image_free(px);
}

TEST_CASE("agent settings: caliper-agent-settings-shot draws the Demos scenarios") {
    const std::string dir = tmp_dir("shot-demos");
    const std::string fake_caliper_data = (fs::path(dir) / "caliper-data").string();
    fs::create_directories(fake_caliper_data);
    for (const std::string scenario :
         {"demos-overview", "demos-license-prompt", "demos-states", "demos-error"}) {
        CAPTURE(scenario);
        acp::SpawnOptions o;
        const std::string file = (fs::path(dir) / (scenario + ".png")).string();
        o.argv = {CALIPER_AGENT_SETTINGS_SHOT_EXE, "--scenario", scenario, "--out", file, "--data-dir",
                  (fs::path(dir) / scenario).string()};
        o.env = {{"CALIPER_AGENT_OFFLINE", "1"}, {"CALIPER_DATA_DIR", fake_caliper_data}};
        acp::RunLimits limits;
        limits.timeout_ms = 120000;
        const acp::RunResult run = acp::run_process(o, limits);
        if (run.out.empty() && run.err.find("cannot draw offscreen") != std::string::npos)
            CALIPER_SKIP_NO_GPU("no offscreen canvas");
        REQUIRE_MESSAGE(run.status.success(), run.err);
        const json j = json::parse(run.out);
        CHECK(j["scenario"] == scenario);
        CHECK(run.out.find("TESTONLY") == std::string::npos);
        auto has_shown = [&](const std::string& needle) {
            for (const auto& t : j["shown"]) {
                if (t == needle) return true;
            }
            return false;
        };
        CHECK(has_shown("Python Features"));
        CHECK(has_shown("Demos"));
        CHECK(has_shown("MNIST"));
        CHECK(has_shown("Built in"));
        CHECK(has_shown("Circuit Trace"));
        CHECK(has_shown("Remove"));
        if (scenario == "demos-overview") {
            CHECK(has_shown("66.6 MB"));
            CHECK(has_shown("~14.5 GB"));
            CHECK(has_shown("Stable Diffusion"));
            CHECK(has_shown("2.7 GB"));
            CHECK(has_shown("Not installed"));
            CHECK(has_shown("Install"));
        } else if (scenario == "demos-license-prompt") {
            CHECK(j["pending_license_demo"] == "circuit-trace");
            CHECK(has_shown("Stable Diffusion"));
            CHECK(has_shown("Accept & Install"));
            CHECK(has_shown("Cancel"));
        } else if (scenario == "demos-states") {
            CHECK(has_shown("Update available"));
            CHECK(has_shown("Update"));
            CHECK(has_shown("Stable Diffusion"));
            CHECK(has_shown("Installed"));
            CHECK(has_shown("Installing..."));
            CHECK_FALSE(j["demo_progress"].get<std::string>().empty());
        } else if (scenario == "demos-error") {
            CHECK_FALSE(j["demo_note"].get<std::string>().empty());
            CHECK(has_shown(j["demo_note"].get<std::string>()));
        }
        int w = 0, h = 0, n = 0;
        unsigned char* px = stbi_load(file.c_str(), &w, &h, &n, 4);
        REQUIRE(px != nullptr);
        CHECK(w == 1440);
        CHECK(h == 1260);
        stbi_image_free(px);
    }
}

TEST_SUITE_END();
