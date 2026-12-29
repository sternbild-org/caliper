// This test checks that the manifests of the bundled instruments identify their blueprint files.
#include "runtime/instrument_host/instrument_manifest.h"

#include <doctest/doctest.h>

#include <filesystem>

TEST_CASE("the bundled instrument manifests resolve to their blueprints") {
    namespace fs = std::filesystem;
    const auto folder = fs::path(CALIPER_TEST_SOURCE_ROOT) / "examples";
    bool found = false;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.path().parent_path().parent_path().filename() != "instruments") continue;
        if (!entry.path().filename().string().ends_with(".caliper.toml")) continue;
        CAPTURE(entry.path());
        const auto result = caliper_host::parse_manifest_file(entry.path().string());
        REQUIRE_MESSAGE(result.ok, result.error);
        if (result.manifest.kind == caliper_host::InstrumentKind::Blueprint) {
            found = true;
            CHECK(fs::is_regular_file(entry.path().parent_path() / result.manifest.blueprint));
        }
    }
    CHECK(found);
}
