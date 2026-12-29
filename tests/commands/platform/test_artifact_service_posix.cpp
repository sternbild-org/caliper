// The artifact service must report a failed file check through the C interface.
#include "protocol/base/app_paths.h"
#include "runtime/instrument_host/host_services.h"
#include "support/platform/test_proc_posix.h"
#include "support/test_temp.h"
#include <caliper/services/artifacts_v1.h>
#include <doctest/doctest.h>

#include <filesystem>

namespace fs = std::filesystem;

namespace {
struct AppData {
    const fs::path root = caliper_test::unique_temp_path("artifact-service");
    const CaliperArtifactsV1* api = nullptr;
    AppData() {
        caliper::set_app_data_dir_override(root.string());
        caliper_host::services_init();
        api = static_cast<const CaliperArtifactsV1*>(caliper_host::services_get(CALIPER_ARTIFACTS_V1));
    }
    ~AppData() {
        caliper_host::services_shutdown();
        caliper::set_app_data_dir_override("");
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}  // namespace

TEST_CASE("artifact service contains file status errors") {
    const AppData data;
    const auto* api = data.api;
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

TEST_CASE("artifact service: a write that fails at the close stores nothing under the digest") {
    const AppData data;
    const auto* api = data.api;
    REQUIRE(api);
    // The stream holds all of it until the close. The limit leaves room for the row of the index.
    const std::string bytes(4000, 'w');
    char digest[65]{};
    int32_t stored;
    {
        const caliper_test::FileSizeLimit limit(3000);
        stored = api->put("weights", bytes.data(), bytes.size(), 0, digest);
    }
    CHECK_FALSE(stored);
    CHECK(fs::is_empty(data.root / "artifacts"));
    CHECK_FALSE(api->exists("weights"));
    // The next call writes all the bytes.
    REQUIRE(api->put("weights", bytes.data(), bytes.size(), 0, digest));
    const char* path = api->path_of(digest);
    REQUIRE(path);
    CHECK(fs::file_size(path) == bytes.size());
}
