// The artifact service must report a failed file check through the C interface.
#include "protocol/base/app_paths.h"
#include "runtime/instrument_host/host_services.h"
#include "support/test_temp.h"
#include <caliper/services/artifacts_v1.h>
#include <doctest/doctest.h>

#include <filesystem>

namespace fs = std::filesystem;

TEST_CASE("artifact service contains file status errors") {
    struct AppData {
        const fs::path root = caliper_test::unique_temp_path("artifact-service");
        AppData() {
            caliper::set_app_data_dir_override(root.string());
            caliper_host::services_init();
        }
        ~AppData() {
            caliper_host::services_shutdown();
            caliper::set_app_data_dir_override("");
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    } data;
    const auto* api = static_cast<const CaliperArtifactsV1*>(caliper_host::services_get(CALIPER_ARTIFACTS_V1));
    REQUIRE(api);
    char digest[65]{}, again[65]{};
    REQUIRE(api->put("sample", "A", 1, 0, digest));
    const auto blob = data.root / "artifacts" / digest;
    REQUIRE(api->exists(digest));
    REQUIRE(fs::equivalent(blob, api->path_of(digest)));
    // A loop makes status fail even when the test account can read every file.
    fs::rename(blob, data.root / "saved");
    fs::create_symlink(blob.filename(), blob);
    std::error_code error;
    (void)fs::status(blob, error);
    REQUIRE(error == std::errc::too_many_symbolic_link_levels);
    CHECK_FALSE(api->put("sample", "A", 1, 0, again));
    CHECK(api->path_of(digest) == nullptr);
    CHECK_FALSE(api->exists(digest));
}
