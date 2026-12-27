// The loader must honor the stamp lock and the last schema that another
// host wrote. Each case owns its instrument copy and data folder.
#include "core/platform/child_process.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/test_temp.h"
#include <caliper/fixture_host.h>
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using namespace caliper_host;

struct SchemaFolder {
    fs::path root = caliper_test::unique_temp_path("schema-stamp");
    fs::path manifest = root / "hello_world.caliper.toml";

    SchemaFolder() {
        fs::create_directories(root);
        const fs::path built(CALIPER_TEST_INSTRUMENTS_DIR);
        const auto library = instrument_library_name("hello_world");
        fs::copy_file(built / library, root / library);
        fs::copy_file(built / manifest.filename(), manifest);
        std::ofstream(manifest, std::ios::app) << "\n[data]\nschema = 2\n";
    }
    ~SchemaFolder() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

TEST_CASE("schema stamp: a failed lock prevents a write and initialization") {
    SchemaFolder folder;
    caliper::testing::FixtureHost host;
    InstrumentLoader loader(host_caps(), folder.root.string());
    REQUIRE(loader.scan_selected(folder.manifest));
    const auto& entry = loader.at(0);
    REQUIRE(entry.status == InstrumentStatus::Ready);
    REQUIRE(raise_data_schema_stamp(entry.data_dir, 1));
    const fs::path dir(entry.data_dir);
    const auto lock = dir / ".caliper-data.lock";
    // A directory blocks the lock file alone. The stamp can still be replaced.
    REQUIRE(fs::remove(lock));
    REQUIRE(fs::create_directory(lock));
    REQUIRE_FALSE(std::ofstream(lock).good());
    REQUIRE(std::ofstream(dir / "probe").good());
    CHECK_FALSE(raise_data_schema_stamp(entry.data_dir, 2));

    InstrumentLoader scan(host_caps(), folder.root.string());
    REQUIRE(scan.scan_selected(folder.manifest));
    CHECK(scan.at(0).status == InstrumentStatus::Failed);
    CHECK_FALSE(loader.launch(0, *host.host()));
    CHECK(entry.status == InstrumentStatus::Failed);
    CHECK(entry.handle == nullptr);
    CHECK(host.log_lines().empty());
    REQUIRE(fs::remove(lock));
    CHECK(read_data_schema_stamp(entry.data_dir) == 1);
}

TEST_CASE("schema stamp: a second host raises the schema before initialization") {
    SchemaFolder folder;
    caliper::testing::FixtureHost host;
    InstrumentLoader loader(host_caps(), folder.root.string());
    REQUIRE(loader.scan_selected(folder.manifest));
    const auto& entry = loader.at(0);
    REQUIRE(entry.status == InstrumentStatus::Ready);
    REQUIRE(raise_data_schema_stamp(entry.data_dir, 1));

    // The descriptor check follows the pre-load read. Wait for the other
    // writer to exit before this host compares and updates the stamp.
    bool wrote = false;
    loader.set_service_check([&](const char*) {
        if (wrote) return true;
        caliper_runner::ChildSpec spec;
        spec.program = CALIPER_STAMP_WRITER;
        spec.args = {entry.data_dir, "3"};
        spec.env = caliper_runner::current_environment();
        std::string error;
        auto child = caliper_runner::start_child(spec, &error);
        REQUIRE_MESSAGE(child, error);
        std::int64_t code;
        REQUIRE(child->wait(&code));
        REQUIRE(code == 0);
        wrote = true;
        return true;
    });
    CHECK_FALSE(loader.launch(0, *host.host()));
    REQUIRE(wrote);
    CHECK(entry.status == InstrumentStatus::Refused);
    CHECK(entry.status_text == data_schema_reason(3, 2));
    CHECK(host.log_lines().empty());
    CHECK(raise_data_schema_stamp(entry.data_dir, 2));
    CHECK(read_data_schema_stamp(entry.data_dir) == 3);
}
}  // namespace
