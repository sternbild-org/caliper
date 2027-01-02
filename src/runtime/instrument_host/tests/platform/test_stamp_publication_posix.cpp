// A failed raise must leave the last schema available to the next launch.
#include "runtime/instrument_host/instrument_loader.h"
#include "support/platform/test_proc_posix.h"
#include "support/test_temp.h"
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace {
namespace fs = std::filesystem;

std::string read_bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

TEST_CASE("data stamp: a late write failure keeps the old schema") {
    using namespace caliper_host;
    const auto dir = caliper_test::unique_temp_path("stamp-write");
    const auto stamp = dir / kDataStampName;
    REQUIRE(raise_data_schema_stamp(dir.string(), 1));
    const auto old = read_bytes(stamp);
    REQUIRE_FALSE(old.empty());
    uint32_t recorded = 1;
    bool raised;
    {
        const caliper_test::FileSizeLimit limit(old.size() - 1);
        raised = raise_data_schema_stamp(dir.string(), 2, &recorded);
    }
    CHECK_FALSE(raised);
    CHECK(recorded == 1);
    CHECK(read_bytes(stamp) == old);
    CHECK(read_data_schema_stamp(dir.string()) == 1);
    for (const auto& entry : fs::directory_iterator(dir))
        CHECK((entry.path() == stamp || entry.path() == dir / ".caliper-data.lock"));
    fs::remove_all(dir);
}
}  // namespace
