#pragma once
#include "runtime/interface_engine/luau_checks.h"
#include <doctest/doctest.h>

#include "protocol/caliper_versions.gen.h"

#include "app/api/command_gateway.h"
#include "app/shell/stream_attach.h"
#include "app/builder/app_session.h"
#include "app/builder/panel_renderer.h"
#include "app/builder/blueprint_page.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_programs.h"
#include "core/jobs/job_system.h"
#include "../support/test_temp.h"
#include "../support/probe_metadata.h"
#include "../support/intervention_metadata.h"
#include <core/commands/approval.h>
#include <core/commands/journal.h>
#include <core/commands/command_table.h>
#include <core/commands/schema.h>
#include <agent/mcp/loopback_http.h>
#include <core/operators/operators.h>
#include <compute/programs/pieces.h>
#include <core/session/session.h>
#include <core/session/frame_snapshot.h>
#include <core/blueprint/format.h>

#include <stb_image.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "../support/test_wait.h"

namespace fs = std::filesystem;
namespace cb = caliper_builder;
using caliper_host::AppSession;
using caliper_host::LaunchOutcome;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {
// A folder of this run's own (../support/test_temp.h), removed when the case ends.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) : path(caliper_test::unique_temp_path("caliper-session-" + name)) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

std::string read_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void write_text(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::string b64(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    unsigned val = 0;
    int bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        bits += 8;
        while (bits >= 0) {
            out.push_back(k[(val >> bits) & 0x3F]);
            bits -= 6;
        }
    }
    if (bits > -6) out.push_back(k[((val << 8) >> (bits + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string unb64(const std::string& in) {
    std::string out;
    unsigned val = 0;
    int bits = -8;
    for (unsigned char c : in) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else break;
        val = (val << 6) + d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(char((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

cb::CommandInvocation inv(const std::string& name, json args = json::object(),
                          cb::CommandOrigin origin = cb::CommandOrigin::ui) {
    cb::CommandInvocation i;
    i.name = name;
    i.args = std::move(args);
    i.origin = origin;
    return i;
}

}  // namespace
