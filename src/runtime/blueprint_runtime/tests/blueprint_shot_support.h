// Provides process and image fixtures for blueprint screenshot tests.
#pragma once
#include "runtime/interface_engine/luau_checks.h"
#include <stb_image.h>

#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/ui/sternbild_theme.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"

#include <core/platform/subprocess.h>
#include <compute/programs/pieces.h>
#include <core/session/piece_commands.h>

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace caliper_host;
using namespace blueprint_test;
using nlohmann::json;

namespace {

caliper_builder::acp::RunResult run_shot(const std::vector<std::string>& args) {
    caliper_builder::acp::SpawnOptions o;
    o.argv = {CALIPER_BLUEPRINT_SHOT_EXE};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    caliper_builder::acp::RunLimits lim;
    lim.timeout_ms = -1;   // run_process waits for the child to exit.
    return caliper_builder::acp::run_process(o, lim);
}

Image load(const std::string& path) {
    Image img;
    int ch = 0;
    unsigned char* px = stbi_load(path.c_str(), &img.w, &img.h, &ch, 4);
    REQUIRE_MESSAGE(px, path);
    img.px.assign(px, px + (size_t)img.w * img.h * 4);
    stbi_image_free(px);
    return img;
}

void write_text_file(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE_MESSAGE(out.good(), path.string());
    out << content;
}

std::string find_caliper_exe() {
    std::error_code ec;
    if (const char* env = std::getenv("CALIPER_TEST_CALIPER_EXE"); env && *env) {
        if (fs::is_regular_file(env, ec)) return env;
    }
    fs::path dir = fs::path(CALIPER_BLUEPRINT_SHOT_EXE).parent_path();
    const char* exe_name = "caliper" CALIPER_EXECUTABLE_SUFFIX;
    while (!dir.empty()) {
        const fs::path candidate = dir / exe_name;
        if (fs::is_regular_file(candidate, ec)) return candidate.string();
        if (dir == dir.root_path()) break;
        dir = dir.parent_path();
    }
    return {};
}

caliper_builder::acp::RunResult run_caliper_shot(const std::string& caliper_exe, const std::vector<std::string>& args,
                                                 const std::string& data_dir) {
    caliper_builder::acp::SpawnOptions o;
    o.argv = {caliper_exe};
    o.argv.insert(o.argv.end(), args.begin(), args.end());
    o.env_remove = {"CALIPER_WORKSPACE"};
    o.env = {{"CALIPER_DATA_DIR", data_dir}, {"CALIPER_AGENT_OFFLINE", "1"}};
    caliper_builder::acp::RunLimits lim;
    lim.timeout_ms = -1;   // run_process waits for the child to exit.
    return caliper_builder::acp::run_process(o, lim);
}

}  // namespace
