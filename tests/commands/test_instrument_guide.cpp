// The loader and the session share a blueprint manifest on disk. Each case
// owns its temporary workspace and reads the guide after the file closes.
#include "core/session/instrument_files.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/blueprint_instrument_fixture.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;
namespace files = caliper_builder::session_detail;

struct Workspace {
    fs::path root = caliper_test::unique_temp_path("caliper-guide");
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

TEST_CASE("An external blueprint keeps its guide when the session rewrites its manifest") {
    Workspace workspace;
    const auto folder = workspace.root / "instruments" / "channels";
    const auto path = folder / "channels.caliper.toml";
    caliper_test::write_blueprint_instrument(folder, "channels", "local.channels", "1.0.0",
        caliper_test::kValidBlueprint, R"(
[guide]
question = "Which channel changed?"
instruction = 'Select "Compare" to inspect the signal.'
)");

    auto check_guide = [&](const char* title) {
        caliper_host::InstrumentLoader loader(caliper_host::host_caps(), (workspace.root / "data").string());
        REQUIRE(loader.scan(folder.string()) == 1);
        const auto& entry = loader.at(0);
        REQUIRE(entry.status == caliper_host::InstrumentStatus::Ready);
        REQUIRE(entry.manifest.guide.has_value());
        CHECK(entry.manifest.guide->title == title);
        CHECK(entry.manifest.guide->question == "Which channel changed?");
        CHECK(entry.manifest.guide->instruction == "Select \"Compare\" to inspect the signal.");
    };
    check_guide("Example blueprint");

    const auto old = files::read_manifest(workspace.root, path);
    REQUIRE(old.error.ok());
    std::ofstream(path) << files::manifest_text(old.id, "Signal Detail", old.version, std::nullopt,
                                                old.blueprint, old.guide);
    check_guide("Signal Detail");
}
}  // namespace
