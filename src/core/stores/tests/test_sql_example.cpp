// Checks that the visualization SQL example recreates an empty temporary table.
#include "core/stores/data_store.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_CASE("the visualization example rebuilds a temporary table") {
    const auto path = std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "tests/support/fixtures/embed_points.sql";
    std::ifstream source(path);
    REQUIRE(source);
    const std::string ddl(std::istreambuf_iterator<char>{source}, {});
    caliper_host::DataStore store;
    REQUIRE(store.open(":memory:"));
    REQUIRE_MESSAGE(store.exec(ddl), store.last_error());
    REQUIRE(store.exec("INSERT INTO embed_points(label, pred, x, y, z) VALUES (1, 2, 0.5, 0.25, 0.75)"));
    REQUIRE_MESSAGE(store.exec(ddl), store.last_error());
    CHECK_MESSAGE(store.exec(
        "SELECT CASE WHEN EXISTS (SELECT 1 FROM duckdb_tables() WHERE table_name = 'embed_points' AND temporary)"
        " AND NOT EXISTS (SELECT 1 FROM embed_points) THEN true ELSE error('expected an empty temp table') END"),
        store.last_error());
}
