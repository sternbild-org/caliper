#include "runtime/instrument_host/instrument_manifest.h"

#include <doctest/doctest.h>

#include <filesystem>

TEST_CASE("the host resolves the example manifests to blueprint fixtures") {
    namespace fs = std::filesystem;
    const auto folder = fs::path(CALIPER_TEST_SOURCE_ROOT) / "src/core/blueprint/tests/fixtures";
    bool found = false;
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (!entry.path().filename().string().ends_with(".caliper.toml")) continue;
        found = true;
        CAPTURE(entry.path());
        const auto result = caliper_host::parse_manifest_file(entry.path().string());
        REQUIRE_MESSAGE(result.ok, result.error);
        CHECK(result.manifest.kind == caliper_host::InstrumentKind::Blueprint);
        CHECK(fs::is_regular_file(folder / result.manifest.blueprint));
    }
    CHECK(found);
}
