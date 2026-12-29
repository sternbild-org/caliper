#pragma once
// Unit tests for `caliper setup` (src/cli/cli_setup.h, src/cli/cli_setup.cpp,
// and setup parsing in src/cli/cli.h).
#include <doctest/doctest.h>

#include "cli/cli_setup.h"
#include "cli/cli.h"
#include "protocol/net/json.h"
#include "../../../tests/support/test_temp.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace caliper_host;
using Command = CommandLine::Command;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name)
        : path(caliper_test::unique_temp_path("caliper-setup-" + name)) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

CommandLine parse(std::vector<const char*> args) {
    args.insert(args.begin(), "caliper");
    return parse_command_line(static_cast<int>(args.size()), args.data());
}

struct RunResult {
    int code = -1;
    std::string out;
    std::string err;
};

RunResult run_cli(const std::vector<const char*>& args, const CliContext& ctx) {
    const CommandLine cl = parse(args);
    REQUIRE_MESSAGE(cl.error.empty(), cl.error);
    std::ostringstream out, err;
    RunResult r;
    r.code = run_subcommand(cl, ctx, out, err);
    r.out = out.str();
    r.err = err.str();
    return r;
}

void write_text(const fs::path& p, const std::string& text, bool executable = false) {
    fs::create_directories(p.parent_path());
    {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        REQUIRE(f.good());
        f << text;
    }
    if (executable) {
        fs::permissions(p, fs::perms::owner_all);
    }
}

std::vector<std::string> read_lines(const fs::path& p) {
    std::vector<std::string> lines;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

}  // namespace
