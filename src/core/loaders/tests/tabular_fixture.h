// Isolated workspace and database for loader queries. Each test owns a fresh fixture.
#pragma once
#include <doctest/doctest.h>

#include "core/loaders/db.h"
#include "core/loaders/tabular.h"
#include "core/loaders/tests/test_util.h"

#include <filesystem>

using namespace caliper_builder;
using namespace caliper_builder::detail;
using namespace loaders_test;
using nlohmann::json;

namespace {

struct Fixture {
    std::string root;  // holds ws/, ws2/ and outside/
    std::string ws;
    std::unique_ptr<Db> db;

    // With `grant`, the file outside/granted.csv is an allowed path.
    explicit Fixture(const std::string& name, bool grant = false) {
        root = fresh_dir(name);
        ws = root + "/ws";
        std::filesystem::create_directories(ws);
        std::filesystem::create_directories(root + "/ws2");
        std::filesystem::create_directories(root + "/outside");
        write_text(ws + "/run.csv", "step,loss\n0,1.5\n1,1.25\n2,1.0\n");
        write_text(ws + "/more.csv", "step,loss,lr\n3,0.75,0.1\n");
        write_text(ws + "/run.tsv", "a\tb\n1\tx\n2\ty\n");
        write_text(ws + "/semi.csv", "# comment\nk;v\n1;NA\n2;5\n");
        write_text(ws + "/rows.json", R"([{"id": 1, "name": "a"}, {"id": 2, "name": "b"}])");
        write_text(ws + "/rows.jsonl", "{\"id\": 1, \"tag\": \"x\"}\n{\"id\": 2, \"tag\": \"y\"}\n{\"id\": 3, \"tag\": null}\n");
        write_text(root + "/ws2/secret.csv", "s\nhidden\n");
        write_text(root + "/outside/secret.csv", "s\nhidden\n");
        write_text(root + "/outside/granted.csv", "g\n1\n");
        DbOptions options;
        options.allowed_directories = {ws};
        if (grant) options.allowed_files = {root + "/outside/granted.csv"};
        options.temp_directory = ws + "/workspace.duckdb.tmp";
        Error e = Db::open(ws + "/workspace.duckdb", options, &db);
        REQUIRE_MESSAGE(e.ok(), e.message);
        REQUIRE(db->execute("COPY (SELECT range AS step, range * 0.5 AS loss FROM range(5)) TO " +
                            sql_literal(ws + "/m.parquet") + " (FORMAT parquet)")
                    .ok());
        REQUIRE(db->execute("COPY (SELECT range AS step, 'b' AS extra FROM range(5, 7)) TO " +
                            sql_literal(ws + "/m2.parquet") + " (FORMAT parquet)")
                    .ok());
    }

    TableMade make(ReaderKind reader, std::vector<std::string> files, const std::string& name,
                   std::optional<std::string> sql = {}, json options = json::object(), bool copy = false,
                   Error* error = nullptr) {
        TabularRead read{reader, std::move(files), std::move(options)};
        TableMade made;
        Error e = make_table_output(*db, read, TableOutput{name, copy, std::move(sql)}, &made);
        if (error) *error = e;
        else REQUIRE_MESSAGE(e.ok(), e.code << ": " << e.message);
        return made;
    }

    json all(const std::string& sql) {
        QueryResult r = db->query(sql, 1000, 5000);
        REQUIRE_MESSAGE(r.error.ok(), r.error.code << ": " << r.error.message);
        return r.rows;
    }
};

}  // namespace
