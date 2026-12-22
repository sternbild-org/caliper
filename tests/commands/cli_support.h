#pragma once
#include "runtime/instrument_host/instrument_loader.h"
// The caliper command line's subcommands (src/cli/cli.h), called as
// main() calls them but with a CliContext of temporary folders, so nothing
// touches the user's instruments and no window ever opens. `dev` starts the app,
// so only its parsing is tested.
#include <doctest/doctest.h>
#include "cli/cli_build.h"
#include "cli/cli.h"
#include "protocol/caliper_versions.gen.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "../support/blueprint_instrument_fixture.h"
#include "../support/test_temp.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "../support/test_wait.h"
namespace fs = std::filesystem;
using namespace caliper_host;
using Command = CommandLine::Command;

namespace {

// A new folder of this run's own (../support/test_temp.h), removed when the case ends.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name)
        : path(caliper_test::unique_temp_path("caliper-cli-" + name)) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

void fake_instrument(const fs::path& dir, const std::string& stem, const std::string& id,
                     const std::string& version, const std::string& extra = "") {
    fs::create_directories(dir);
    std::ofstream(dir / (stem + ".caliper.toml")) <<
        "[instrument]\nid=\"" << id << "\"\nname=\"Example\"\nversion=\"" << version <<
        "\"\n[compat]\nabi_epoch=4\n" << extra;
    std::ofstream(dir / instrument_library_name(stem)) << "library bytes";
}

CommandLine parse(std::vector<const char*> args) {
    args.insert(args.begin(), "caliper");
    return parse_command_line((int)args.size(), args.data());
}

struct Run {
    int code = -1;
    std::string out, err;
};

Run run(const std::vector<const char*>& args, const CliContext& ctx) {
    const CommandLine cl = parse(args);
    REQUIRE_MESSAGE(cl.error.empty(), cl.error);
    std::ostringstream out, err;
    Run r;
    r.code = run_subcommand(cl, ctx, out, err);
    r.out = out.str();
    r.err = err.str();
    return r;
}

CliContext context(const TempDir& t) {
    CliContext c;
    c.caps = HostCaps{4, "0.6.0", {"caliper.ui.v1", "caliper.log.v1"}, "", ""};
    c.sdk_version = "0.3.0";
    c.user_dir = t.str("user");
    c.shipped_dir = t.str("shipped");
    c.data_root = t.str("data");
    return c;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace
