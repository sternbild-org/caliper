// Tests of LoaderStore: the end-to-end path from dropped files to catalog
// sources and back after reopening, saving and removing loaders, grants,
// failed runs, name clashes, and every reader through a run.
#include "support/builder/loader_records.h"
#include "support/scoped_env.h"
#include <core/loaders/paths.h>
#include <core/loaders/store.h>

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

#include "core/loaders/db.h"
#include "core/loaders/tests/store_fixture.h"
#include "core/loaders/tests/test_formats.h"
#include "core/stores/duckdb_sizing.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb_image_write.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

using namespace caliper_builder;
using namespace loaders_test;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Writes a Parquet file through DuckDB's COPY, in an in-memory database that may write to `dir`.
void write_parquet(const std::string& dir, const std::string& file, const std::string& select) {
    std::unique_ptr<detail::Db> db;
    detail::DbOptions o;
    o.allowed_directories = {dir};
    REQUIRE(detail::Db::open("", o, &db).ok());
    Error e = db->execute("COPY (" + select + ") TO " + detail::sql_literal(dir + "/" + file) + " (FORMAT parquet)");
    REQUIRE_MESSAGE(e.ok(), e.message);
}

using store_test::open_store;
using store_test::TestStore;

const LoadedSource* find(const std::vector<LoadedSource>& v, const std::string& id) {
    for (const LoadedSource& s : v) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

RunResult run_ok(TestStore& store, const std::string& id) {
    RunResult r = store.writer.run(id);
    REQUIRE_MESSAGE(r.error.ok(), id << ": " << r.error.code << " " << r.error.where << ": " << r.error.message);
    return r;
}

Loader loader_from(const std::string& text) {
    LoaderParse p = parse_loader(text);
    REQUIRE_MESSAGE(p.error.ok(), p.error.code << " " << p.error.where << ": " << p.error.message);
    return p.loader;
}

void collect(void* context, void* data, int size) {
    append(*static_cast<std::vector<uint8_t>*>(context), data, static_cast<std::size_t>(size));
}

}  // namespace

TEST_CASE("end to end: a Parquet file and a safetensors file become sources that survive a reopen") {
    const std::string ws = fresh_dir("e2e") + "/workspace";
    fs::create_directories(ws + "/data");
    write_parquet(ws + "/data", "metrics.parquet", "SELECT range AS step, 1.0 / (range + 1) AS loss FROM range(5)");
    write_bytes(ws + "/data/model.safetensors",
                make_safetensors(R"({"layers.0.attn":{"dtype":"F32","shape":[2,3],"data_offsets":[0,24]},)"
                                 R"("bias":{"dtype":"F16","shape":[2],"data_offsets":[24,28]}})",
                                 [] {
                                     std::vector<uint8_t> d = raw(std::vector<float>{1, 2, 3, 4, 5, 6});
                                     append(d, raw(std::vector<uint16_t>{0x3C00, 0xB800}));
                                     return d;
                                 }()));
    {
        TestStore store = open_store(ws);
        std::vector<StoreWriter::ImportItem> items =
            store.writer.import_files({ws + "/data/metrics.parquet", ws + "/data/model.safetensors"});
        REQUIRE(items.size() == 2);
        for (const auto& item : items) REQUIRE_MESSAGE(item.error.ok(), item.path << ": " << item.error.message);
        CHECK(items[0].loader_id == "metrics");
        CHECK(items[1].loader_id == "model");
        CHECK(fs::exists(ws + "/loaders/metrics.loader.toml"));
        CHECK(fs::exists(ws + "/loaders/model.loader.toml"));

        RunResult table = run_ok(store, "metrics");
        REQUIRE(table.sources.size() == 1);
        RunResult tensors = run_ok(store, "model");
        CHECK(tensors.sources.size() == 2);

        LoaderStore::SourceGet t = store->describe("table:metrics");
        REQUIRE(t.error.ok());
        const json entry = t.source.to_json();
        CHECK(entry["kind"] == "table");
        CHECK(entry["origin"] == json{{"loader", "metrics"}, {"file", "data/metrics.parquet"}});
        CHECK(entry["columns"] == json::parse(R"([{"name": "step", "type": "BIGINT"}, {"name": "loss", "type": "DOUBLE"}])"));
        CHECK(entry["rows"] == 5);
        CHECK(entry["dtype"].is_null());
        CHECK(entry["shape"].is_null());
        CHECK(entry["wire"] == true);
        CHECK(entry["updated_at"].get<std::string>().size() == 20);
        for (const char* key : {"id", "kind", "name", "title", "origin", "columns", "rows", "dtype", "shape", "rate_hz",
                                "bytes", "wire", "warnings", "updated_at"}) {
            CHECK_MESSAGE(entry.contains(key), key);
        }
        CHECK(entry.size() == 14);
        CHECK(t.source.table_mode == "view");

        LoaderStore::SourceGet w = store->describe("tensor:model_layers_0_attn");
        REQUIRE(w.error.ok());
        CHECK(w.source.to_json()["dtype"] == "f32");
        CHECK(w.source.to_json()["shape"] == json::array({2, 3}));
        CHECK(w.source.to_json()["bytes"] == 24);
        CHECK(w.source.title == "layers.0.attn");
        CHECK(w.source.tensor == "layers.0.attn");
        CHECK_FALSE(w.source.derived);

        LoaderStore::Sample s = store->sample("table:metrics", 2);
        REQUIRE(s.error.ok());
        CHECK(s.value["rows"] == json::parse("[[0, 1.0], [1, 0.5]]"));
        CHECK(s.value["truncated"] == true);
        s = store->sample("tensor:model_layers_0_attn");
        REQUIRE(s.error.ok());
        CHECK(s.value["stats"]["min"] == 1.0);
        CHECK(s.value["stats"]["max"] == 6.0);
        CHECK(s.value["stats"]["mean"] == 3.5);
        CHECK(s.value["slice"]["values"] == json::parse("[[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]"));
        QueryResult q = store->query("SELECT sum(step) FROM metrics");
        REQUIRE(q.error.ok());
        CHECK(q.rows == json::parse("[[10]]"));
    }
    {
        TestStore store = open_store(ws);
        std::vector<LoadedSource> all = store->sources();
        CHECK(all.size() == 3);
        CHECK(find(all, "table:metrics"));
        CHECK(find(all, "tensor:model_bias"));
        CHECK(store->sources("tensor").size() == 2);
        CHECK(store->sources("", "model_l").size() == 1);
        CHECK(store->sources("", "", 1).size() == 1);
        TensorResult bias = store->load_tensor("tensor:model_bias");
        REQUIRE(bias.error.ok());
        CHECK(bias.tensor.element(1) == -0.5);
        LoaderStore::Sample s = store->sample("table:metrics", 10);
        REQUIRE(s.error.ok());
        CHECK(s.value["rows"].size() == 5);
        std::vector<LoaderRecord> loaders = store->list();
        REQUIRE(loaders.size() == 2);
        CHECK(loaders[0].last_status == "ok");
        CHECK(loaders[0].recipe.find("caliper_loader = 0") == 0);
        CHECK(store->describe("table:nothing").error.code == "catalog.not_found");
        CHECK(store->load_tensor("table:metrics").error.code == "catalog.not_a_tensor");
    }
    // The database is rebuilt from the workspace files.
    fs::remove(ws + "/workspace.duckdb");
    fs::remove(ws + "/workspace.duckdb.wal");
    {
        TestStore store = open_store(ws);
        CHECK(store->sources().size() == 3);
        LoaderStore::Sample s = store->sample("tensor:model_layers_0_attn");
        REQUIRE(s.error.ok());
        CHECK(s.value["stats"]["max"] == 6.0);
        CHECK(store->query("SELECT count(*) FROM metrics").rows == json::parse("[[5]]"));
    }
}

TEST_CASE("workspace memory limits follow the selected override and keep the requested thread count") {
    using caliper_test::ScopedEnv;
    // Both thread overrides differ from the workspace option. Only the memory override applies here.
    ScopedEnv threads(caliper_env::kDuckdbThreads, "1");
    ScopedEnv data_threads(caliper_env::kDuckdbDataThreads, "3");
    const auto defaults = caliper_host::duckdb_default_limits(
        caliper_host::kWorkspaceDuckDBLimits, caliper_host::machine_resources());
    // The sizing rule returns decimal MB. DuckDB displays the setting with the same units as format_bytes.
    const int64_t default_mb = std::stoll(defaults.memory_limit);
    auto check = [](const char* name, const char* global, const char* data, int64_t mb, StoreOptions options = {}) {
        ScopedEnv global_limit(caliper_env::kDuckdbMemoryLimit, global);
        ScopedEnv data_limit(caliper_env::kDuckdbDataMemoryLimit, data);
        CAPTURE(mb);
        TestStore store = open_store(fresh_dir(name), options);
        const QueryResult result = store->query(
            "SELECT current_setting('memory_limit') = format_bytes(" + std::to_string(mb * 1000000) +
            "), current_setting('threads')");
        REQUIRE_MESSAGE(result.error.ok(), result.error.message);
        CHECK(result.rows == json{{true, options.threads}});
        CHECK(store->query("SELECT count(*) FROM caliper.loaders").rows == json{{0}});
    };

    // Distinct valid limits below the workspace floor make each source identifiable.
    SUBCASE("refused global limit") { check("memory_bad_global", "a bucket", nullptr, default_mb); }
    SUBCASE("refused data limit") { check("memory_bad_data", nullptr, "1bucket", default_mb); }
    SUBCASE("a refused data limit excludes the global limit") {
        check("memory_bad_data_global", "256MB", "1bucket", default_mb);
    }
    SUBCASE("no override") { check("memory_default", nullptr, nullptr, default_mb); }
    SUBCASE("global limit") { check("memory_global", "256MB", nullptr, 256); }
    SUBCASE("data limit before global limit") { check("memory_data", "256MB", "512MB", 512); }
    SUBCASE("explicit options before the environment") {
        StoreOptions options;
        options.memory_limit = "128MB";
        options.threads = 4;  // Distinct from the default and both environment values.
        check("memory_explicit", "256MB", "512MB", 128, options);
    }
}

TEST_CASE("a refused explicit memory limit fails the workspace database open") {
    caliper_test::ScopedEnv global(caliper_env::kDuckdbMemoryLimit, nullptr);
    caliper_test::ScopedEnv data(caliper_env::kDuckdbDataMemoryLimit, nullptr);
    detail::DbOptions options;
    options.memory_limit = "a bucket";
    std::unique_ptr<detail::Db> db;
    const std::string file = fresh_dir("memory_bad_option") + "/workspace.duckdb";
    const Error error = detail::Db::open(file, options, &db);
    CHECK(error.code == caliper_codes::kLoaderDatabase);
    CHECK(error.where == file);
    CHECK_FALSE(db);
}

TEST_CASE("a refused environment memory limit preserves a workspace file error") {
    caliper_test::ScopedEnv global(caliper_env::kDuckdbMemoryLimit, "a bucket");
    caliper_test::ScopedEnv data(caliper_env::kDuckdbDataMemoryLimit, nullptr);
    const std::string ws = fresh_dir("memory_bad_file");
    const std::string file = ws + "/workspace.duckdb";
    write_text(file, "invalid database");
    const StoreOpen opened = LoaderStore::open(ws);
    CHECK(opened.error.code == caliper_codes::kLoaderDatabase);
    CHECK(opened.error.where == file);
    CHECK(opened.error.message.find("not a valid DuckDB database") != std::string::npos);
    CHECK_FALSE(opened.store);
}

TEST_CASE("the store gives out its one writer again only after the holder returns it") {
    StoreOpen opened = LoaderStore::open(fresh_dir("store_one_writer"));
    REQUIRE(opened.error.ok());
    auto writer = opened.store->take_writer();
    REQUIRE(writer);
    CHECK_FALSE(opened.store->take_writer());
    // A read does not need the writer.
    CHECK(opened.store->list().empty());
    writer.reset();
    CHECK(opened.store->take_writer());
}

TEST_CASE("save, get, run with SQL and transforms, and remove") {
    const std::string ws = fresh_dir("store_crud");
    write_text(ws + "/runs/a.csv", "step,loss\n0,2.0\n1,1.0\n");
    write_text(ws + "/runs/b.csv", "step,loss\n2,0.5\n");
    write_bytes(ws + "/w.npy", make_npy("{'descr': '<f4', 'fortran_order': False, 'shape': (2, 2), }",
                                        raw(std::vector<float>{1, 1, 1, 3})));
    TestStore store = open_store(ws);
    Loader csv = loader_from(R"(caliper_loader = 0
[loader]
id = "runs"
[input]
path = "runs/*.csv"
[[output]]
name = "late"
sql = "SELECT step, loss FROM input WHERE step > 0;"
[[output]]
name = "order"
mode = "table"
)");
    REQUIRE(store.writer.save(csv).ok());
    LoaderStore::LoaderGet got = store->get("runs");
    REQUIRE(got.error.ok());
    CHECK(got.loader.to_json() == csv.to_json());
    CHECK(got.record.last_status == "never");
    RunResult r = run_ok(store, "runs");
    REQUIRE(r.sources.size() == 2);
    CHECK(find(r.sources, "table:late")->rows == 2);
    const LoadedSource* order = find(r.sources, "table:order");
    CHECK(order->rows == 3);
    CHECK(order->table_mode == "table");
    CHECK(order->warnings.size() == 1);  // "order" is an SQL keyword
    CHECK(order->file == "runs/*.csv");
    CHECK(store->query("SELECT count(*) FROM \"order\"").rows == json::parse("[[3]]"));

    // A third file appears in the view when the loader runs again.
    write_text(ws + "/runs/c.csv", "step,loss\n3,0.25\n");
    run_ok(store, "runs");
    CHECK(store->describe("table:late").source.rows == 3);

    Loader npy = loader_from(R"(caliper_loader = 0
[loader]
id = "w"
[input]
path = "w.npy"
[[output]]
name = "w_raw"
[[output]]
name = "w_entropy"
  [[output.transform]]
  op = "reduce"
  axis = 1
  fn = "entropy"
)");
    REQUIRE(store.writer.save(npy).ok());
    r = run_ok(store, "w");
    const LoadedSource* raw_src = find(r.sources, "tensor:w_raw");
    const LoadedSource* ent = find(r.sources, "tensor:w_entropy");
    REQUIRE(raw_src);
    REQUIRE(ent);
    CHECK_FALSE(raw_src->derived);
    CHECK(ent->derived);
    CHECK(ent->shape == std::vector<int64_t>{2});
    CHECK(fs::exists(ws + "/tensors/w_entropy.npy"));
    CHECK_FALSE(fs::exists(ws + "/tensors/w_entropy.npy.tmp"));
    TensorResult t = store->load_tensor("tensor:w_entropy");
    REQUIRE(t.error.ok());
    CHECK(t.tensor.element(0) == doctest::Approx(std::log(2.0)));
    CHECK(t.tensor.element(1) == doctest::Approx(-(0.25 * std::log(0.25) + 0.75 * std::log(0.75))));

    REQUIRE(store.writer.remove("w").ok());
    CHECK_FALSE(fs::exists(ws + "/tensors/w_entropy.npy"));
    CHECK_FALSE(fs::exists(ws + "/loaders/w.loader.toml"));
    CHECK(store->describe("tensor:w_raw").error.code == "catalog.not_found");
    REQUIRE(store.writer.remove("runs").ok());
    CHECK_FALSE(store->query("SELECT * FROM late").error.ok());
    CHECK(store->sources().empty());
    CHECK(store->list().empty());
    CHECK(store.writer.remove("runs").code == "loader.not_found");
    CHECK(store.writer.run("runs").error.code == "loader.not_found");
    CHECK(store->get("Bad Id").error.code == "loader.not_found");
}

TEST_CASE("a failed run keeps the previous sources and records the error") {
    const std::string ws = fresh_dir("store_fail");
    write_text(ws + "/m.csv", "step,loss\n0,1\n");
    TestStore store = open_store(ws);
    REQUIRE(store.writer.save(loader_from(R"(caliper_loader = 0
[loader]
id = "m"
[input]
path = "m.csv"
[[output]]
name = "m_loss"
mode = "table"
sql = "SELECT loss FROM input"
)")).ok());
    run_ok(store, "m");
    write_text(ws + "/m.csv", "step,other\n0,1\n");
    RunResult r = store.writer.run("m");
    CHECK(r.error.code == "loader.sql");
    CHECK(store->describe("table:m_loss").error.ok());
    CHECK(store->query("SELECT count(*) FROM m_loss").rows == json::parse("[[1]]"));
    LoaderStore::LoaderGet got = store->get("m");
    CHECK(got.record.last_status == "error");
    CHECK(got.record.last_error_code == "loader.sql");
    CHECK_FALSE(got.record.last_run_at.empty());

    // A loader whose SQL is not a SELECT fails the same way.
    REQUIRE(store.writer.save(loader_from(R"(caliper_loader = 0
[loader]
id = "bad"
[input]
path = "m.csv"
[[output]]
name = "bad_out"
sql = "DROP TABLE m_loss"
)")).ok());
    r = store.writer.run("bad");
    CHECK(r.error.code == "loader.sql_not_select");
    CHECK(r.error.where == "output[0].sql");
    CHECK(store->query("SELECT count(*) FROM m_loss").rows == json::parse("[[1]]"));
}

TEST_CASE("source names belong to one loader") {
    const std::string ws = fresh_dir("store_clash");
    write_text(ws + "/a.csv", "x\n1\n");
    TestStore store = open_store(ws);
    const std::string recipe = "caliper_loader = 0\n[loader]\nid = \"%\"\n[input]\npath = \"a.csv\"\n[[output]]\nname = \"same\"\n";
    for (const char* id : {"one", "two"}) {
        std::string text = recipe;
        text.replace(text.find('%'), 1, id);
        REQUIRE(store.writer.save(loader_from(text)).ok());
    }
    run_ok(store, "one");
    RunResult r = store.writer.run("two");
    CHECK(r.error.code == "loader.source_exists");
    CHECK(store->describe("table:same").source.loader == "one");
}

TEST_CASE("grants for files outside the workspace") {
    const std::string root = fresh_dir("store_grants");
    const std::string ws = root + "/ws";
    write_text(root + "/dropped/run.csv", "x\n1\n2\n");
    write_text(root + "/dropped/other.csv", "x\n9\n");
    write_text(root + "/folder/f.csv", "x\n5\n");
    {
        TestStore store = open_store(ws);
        // A loader cannot name an outside file the user did not grant.
        Loader l = loader_from("caliper_loader = 0\n[loader]\nid = \"o\"\n[input]\npath = \"" + root +
                               "/dropped/other.csv\"\n[[output]]\nname = \"o\"\n");
        CHECK(store.writer.save(l).code == "loader.path_not_allowed");
        CHECK(store.writer.import_files({root + "/dropped/other.csv"}, false)[0].error.code == "loader.path_not_allowed");
        // Dropping a file grants it.
        std::vector<StoreWriter::ImportItem> items = store.writer.import_files({root + "/dropped/run.csv"});
        REQUIRE(items[0].error.ok());
        CHECK(store->granted_files() == std::vector<std::string>{fs::canonical(root + "/dropped/run.csv").string()});
        RunResult r = run_ok(store, items[0].loader_id);
        CHECK(r.sources[0].file == fs::canonical(root + "/dropped/run.csv").string());
        CHECK(store->query("SELECT count(*) FROM run").rows == json::parse("[[2]]"));
        // The SQL of a query still cannot read the file next to it.
        CHECK(store->query("SELECT * FROM read_csv(" + detail::sql_literal(root + "/dropped/other.csv") + ")").error.code ==
              "loader.path_not_allowed");
        REQUIRE(store.writer.grant(root + "/folder").ok());
        CHECK(store->query("SELECT * FROM read_csv(" + detail::sql_literal(root + "/folder/f.csv") + ")").error.ok());
        CHECK(store.writer.grant("/").code == "loader.path_not_allowed");
        CHECK(store.writer.grant(root + "/nothing").code == "loader.io");
        CHECK(store.writer.grant(ws).ok());  // inside the workspace: nothing to record
        CHECK(store->granted_folders().size() == 1);
    }
    std::string text;
    {
        std::ifstream in(ws + "/inputs.toml");
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    CHECK(text.find("caliper_inputs = 0") == 0);
    TestStore store = open_store(ws);
    CHECK(store->granted_files().size() == 1);
    CHECK(store->granted_folders().size() == 1);
    CHECK(store->query("SELECT count(*) FROM run").rows == json::parse("[[2]]"));
}

TEST_CASE("every reader through a run") {
    const std::string ws = fresh_dir("store_readers");
    write_text(ws + "/t.tsv", "a\tb\n1\tx\n");
    write_text(ws + "/r.json", R"([{"a": 1}, {"a": 2}])");
    write_text(ws + "/r.jsonl", "{\"a\": 1}\n");
    write_bytes(ws + "/n.npz", make_zip({{"x.npy", make_npy("{'descr': '<i2', 'fortran_order': False, 'shape': (2,), }",
                                                              raw(std::vector<int16_t>{1, 2}))},
                                         {"y.npy", make_npy("{'descr': '>i2', 'fortran_order': False, 'shape': (1,), }",
                                                            {0x01, 0x00})}}));
    WavSpec spec;
    spec.channels = 2;
    spec.rate = 16000;
    write_bytes(ws + "/s.wav", make_wav(spec, raw(std::vector<int16_t>{1, 2, 3, 4})));
    for (const char* name : {"img_a", "img_b"}) {
        std::vector<uint8_t> png;
        const std::vector<uint8_t> px = {10, 20, 30, 40};
        stbi_write_png_to_func(collect, &png, 2, 2, 1, px.data(), 2);
        write_bytes(ws + "/images/" + name + ".png", png);
    }
    write_bytes(ws + "/m.arrow", {'A', 'R', 'R', 'O', 'W', '1', 0, 0});
    write_bytes(ws + "/d.h5", {0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n'});
    write_bytes(ws + "/model.pt", {0x80, 0x02, '.'});
    write_text(ws + "/notes.txt", "hello");

    TestStore store = open_store(ws);
    std::vector<StoreWriter::ImportItem> items = store.writer.import_files(
        {ws + "/t.tsv", ws + "/r.json", ws + "/r.jsonl", ws + "/n.npz", ws + "/s.wav", ws + "/m.arrow", ws + "/d.h5",
         ws + "/model.pt", ws + "/notes.txt", ws + "/missing.csv"});
    REQUIRE(items.size() == 10);
    for (int i = 0; i < 7; ++i) REQUIRE_MESSAGE(items[i].error.ok(), items[i].path << ": " << items[i].error.message);
    CHECK(items[7].error.code == "loader.pickle_refused");
    CHECK(items[8].error.code == "loader.no_reader");
    CHECK(items[9].error.code == "loader.io");
    CHECK(items[1].loader_id == "r");
    CHECK(items[2].loader_id == "r-2");

    CHECK(run_ok(store, "t").sources[0].columns->size() == 2);
    CHECK(run_ok(store, "r").sources[0].rows == 2);
    // Both JSON loaders name their table "r", so the second one clashes.
    CHECK(store.writer.run("r-2").error.code == "loader.source_exists");
    RunResult npz = run_ok(store, "n");
    CHECK(npz.sources.size() == 2);
    CHECK(find(npz.sources, "tensor:n_x"));
    CHECK(find(npz.sources, "tensor:n_y")->derived);
    CHECK(store->load_tensor("tensor:n_y").tensor.element(0) == 256);
    RunResult wav = run_ok(store, "s");
    CHECK(*wav.sources[0].rate_hz == 16000);
    CHECK(wav.sources[0].to_json()["rate_hz"] == 16000.0);
    CHECK(wav.sources[0].shape == std::vector<int64_t>{2, 2});
    CHECK(store.writer.run("m").error.code == "loader.arrow_not_available");
    CHECK(store.writer.run("d").error.code == "loader.hdf5_not_available");

    // A glob of images makes one tensor per file.
    REQUIRE(store.writer.save(loader_from("caliper_loader = 0\n[loader]\nid = \"imgs\"\n[input]\npath = \"images/*.png\"\n"
                                    "[reader]\nchannels = 3\n[[output]]\nname = \"img\"\n"))
                .ok());
    RunResult imgs = run_ok(store, "imgs");
    REQUIRE(imgs.sources.size() == 2);
    CHECK(imgs.sources[0].id == "tensor:img_img_a");
    CHECK(imgs.sources[0].shape == std::vector<int64_t>{2, 2, 3});
    CHECK(imgs.sources[0].title == "img (img_a.png)");

    // A Python loader runs only with the caller's approval (test_python_loader.cpp has the rest).
    REQUIRE(store.writer.save(loader_from("caliper_loader = 0\n[loader]\nid = \"py\"\n[input]\npath = \"t.tsv\"\n"
                                    "reader = \"python\"\n[reader]\nscript = \"s.py\"\n[[output]]\nname = \"py\"\n"
                                    "table = \"*\"\n"))
                .ok());
    CHECK(store.writer.run("py").error.code == "loader.python_needs_approval");
    // A named tensor that the file lacks.
    REQUIRE(store.writer.save(loader_from("caliper_loader = 0\n[loader]\nid = \"nz\"\n[input]\npath = \"n.npz\"\n"
                                    "[[output]]\nname = \"nz\"\ntensor = \"absent\"\n"))
                .ok());
    CHECK(store.writer.run("nz").error.code == "loader.tensor_not_found");
    // A pickle that sneaks in under a reader's extension is still refused.
    write_bytes(ws + "/sneaky.npy", {0x80, 0x04, 0x95, 0, 0});
    REQUIRE(store.writer.save(loader_from("caliper_loader = 0\n[loader]\nid = \"sneaky\"\n[input]\npath = \"sneaky.npy\"\n"
                                    "reader = \"npy\"\n[[output]]\nname = \"sneaky\"\n"))
                .ok());
    CHECK(store.writer.run("sneaky").error.code == "loader.pickle_refused");
}

TEST_CASE("the rows follow the loader files") {
    const std::string ws = fresh_dir("store_sync");
    write_text(ws + "/a.csv", "x\n1\n");
    { open_store(ws); }
    // A loader file written by hand, and a broken one.
    write_text(ws + "/loaders/hand.loader.toml",
               "# written by hand\ncaliper_loader = 0\n[loader]\nid = \"hand\"\n[input]\npath = \"a.csv\"\n[[output]]\nname = \"hand\"\n");
    write_text(ws + "/loaders/broken.loader.toml", "caliper_loader = 0\n[loader\n");
    write_text(ws + "/loaders/other.loader.toml",
               "caliper_loader = 0\n[loader]\nid = \"different\"\n[input]\npath = \"a.csv\"\n[[output]]\nname = \"o\"\n");
    {
        TestStore store = open_store(ws);
        std::vector<LoaderRecord> list = store->list();
        REQUIRE(list.size() == 3);
        CHECK(list[0].id == "broken");
        CHECK(list[0].last_status == "error");
        CHECK(list[0].last_error_code == "loader.parse");
        CHECK(list[1].id == "hand");
        CHECK(list[1].last_status == "never");
        CHECK(list[1].recipe.find("# written by hand") == 0);
        CHECK(list[2].last_error_code == "loader.bad_id");
        run_ok(store, "hand");
        CHECK(store.writer.run("broken").error.code == "loader.parse");
    }
    fs::remove(ws + "/loaders/hand.loader.toml");
    {
        TestStore store = open_store(ws);
        CHECK(store->list().size() == 2);
        CHECK(store->sources().empty());
        CHECK_FALSE(store->query("SELECT * FROM hand").error.ok());
    }
    // rebuild() runs every loader that parses.
    write_text(ws + "/loaders/hand.loader.toml",
               "caliper_loader = 0\n[loader]\nid = \"hand\"\n[input]\npath = \"a.csv\"\n[[output]]\nname = \"hand\"\n");
    TestStore store = open_store(ws);
    REQUIRE(store.writer.rebuild().ok());
    CHECK(store->describe("table:hand").error.ok());
    CHECK(store->get("hand").record.last_status == "ok");
}

TEST_CASE("a protected file is found by its path resolved, by a link, a case variant or a hard link, and by its folder") {
    const std::string root = fresh_dir("protected");
    const fs::path settings = fs::path(root) / "settings";
    const fs::path file = settings / "agent-permissions.json";
    write_text(file.string(), "{\"version\": 1}");
    protect_file(file.string());
    CHECK(touches_protected_file(file.string()));
    // A relative path with "..", and a case variant of the name and the folder.
    CHECK(touches_protected_file((settings / "sub" / ".." / "agent-permissions.json").string()));
    CHECK(touches_protected_file((fs::path(root) / "SETTINGS" / "Agent-Permissions.JSON").string()));
    // The folder that holds it, and a folder above, count for a removal.
    CHECK(touches_protected_file(settings.string()));
    CHECK(touches_protected_file(root));
    // Other names do not, nor a sibling whose name begins the same way.
    CHECK_FALSE(touches_protected_file((settings / "agent-permissions.json.tmp").string()));
    CHECK_FALSE(touches_protected_file((settings / "workspace" / "agent-permissions.json").string()));
    CHECK_FALSE(touches_protected_file((fs::path(root) / "settings2").string()));
    CHECK_FALSE(touches_protected_file((settings / "workspace").string()));
}

TEST_CASE("query silence watchdog: default override, stalled timeout, and multi-chunk progress") {
    using caliper_test::ScopedEnv;

    {
        ScopedEnv query_env("CALIPER_QUERY_SILENCE_MS", nullptr);
        ScopedEnv global_env("CALIPER_WATCHDOG_SILENCE_MS", nullptr);
        CHECK(default_query_silence_ms() == 30000);

        global_env.set("42000");
        CHECK(default_query_silence_ms() == 42000);

        query_env.set("15500");
        CHECK(default_query_silence_ms() == 15500);
    }

    const std::string ws = fresh_dir("query_watchdog");
    TestStore store = open_store(ws);

    // A heavy query that produces no observable progress within a short silence
    // window is interrupted with query.timeout.
    QueryResult stalled = store->query("SELECT count(*) FROM range(10000000000) a", 10, 80);
    CHECK(stalled.error.code == "query.timeout");
    CHECK(stalled.error.message.find("silence limit") != std::string::npos);
    CHECK(stalled.total_rows == 0);
    CHECK_FALSE(stalled.truncated);
    CHECK_FALSE(stalled.next_cursor.has_value());
    CHECK(store->query("SELECT 1").rows == json::parse("[[1]]"));

    // Exercise all result chunks with the product silence policy.
    constexpr uint64_t kSteadyRows = 100000;
    QueryResult steady = store->query(
        "SELECT i, md5(CAST(i AS VARCHAR)), md5(CAST(i + 1 AS VARCHAR)) FROM range(100000) t(i)",
        kSteadyRows, default_query_silence_ms());
    REQUIRE_MESSAGE(steady.error.ok(), steady.error.code << ": " << steady.error.message);
    CHECK(steady.rows.size() == kSteadyRows);
    CHECK(steady.total_rows == kSteadyRows);
    CHECK_FALSE(steady.truncated);
    CHECK_FALSE(steady.next_cursor.has_value());

    // Zero uses default_query_silence_ms(), and silence windows above 60 s are accepted.
    QueryResult zero_default = store->query("SELECT 42", 10, 0);
    REQUIRE_MESSAGE(zero_default.error.ok(), zero_default.error.message);
    CHECK(zero_default.rows == json::parse("[[42]]"));

    QueryResult long_silence = store->query("SELECT 43", 10, 120000);
    REQUIRE_MESSAGE(long_silence.error.ok(), long_silence.error.message);
    CHECK(long_silence.rows == json::parse("[[43]]"));
}

TEST_CASE("query cursor paging and total_rows past 100,000 rows") {
    const std::string ws = fresh_dir("query_paging");
    TestStore store = open_store(ws);

    // Page 1: request 150,000 rows from a 250,000-row result (no 100k cap).
    // Each query must use the same order because a cursor counts rows in that order.
    const char* ordered = "SELECT i FROM range(250000) t(i) ORDER BY i";
    QueryResult p1 = store->query(ordered, 150000, default_query_silence_ms(), 0);
    REQUIRE_MESSAGE(p1.error.ok(), p1.error.code << ": " << p1.error.message);
    REQUIRE(p1.rows.size() == 150000);
    CHECK(p1.total_rows == 250000);
    CHECK(p1.truncated);
    REQUIRE(p1.next_cursor.has_value());
    CHECK(*p1.next_cursor == 150000);
    CHECK(p1.rows.front() == json::array({0}));
    CHECK(p1.rows.back() == json::array({149999}));
    const json p1_json = p1.to_json();
    CHECK(p1_json["total_rows"] == 250000);
    CHECK(p1_json["next_cursor"] == 150000);
    CHECK(p1_json["truncated"] == true);

    // Page 2: resume from next_cursor to collect the remaining 100,000 rows.
    QueryResult p2 = store->query(ordered, 150000, default_query_silence_ms(), *p1.next_cursor);
    REQUIRE_MESSAGE(p2.error.ok(), p2.error.code << ": " << p2.error.message);
    REQUIRE(p2.rows.size() == 100000);
    CHECK(p2.total_rows == 250000);
    CHECK_FALSE(p2.truncated);
    CHECK_FALSE(p2.next_cursor.has_value());
    CHECK(p2.rows.front() == json::array({150000}));
    CHECK(p2.rows.back() == json::array({249999}));
    const json p2_json = p2.to_json();
    CHECK(p2_json["total_rows"] == 250000);
    CHECK(p2_json["next_cursor"].is_null());
    CHECK(p2_json["truncated"] == false);

    // Verify exact row continuity across both pages.
    for (uint64_t i = 0; i < 150000; ++i) REQUIRE(p1.rows[i][0] == i);
    for (uint64_t i = 0; i < 100000; ++i) REQUIRE(p2.rows[i][0] == 150000 + i);

    // Mid-chunk cursor crossing a DuckDB chunk boundary (2048 rows).
    QueryResult mid = store->query("SELECT i FROM range(5000) t(i) ORDER BY i", 20, default_query_silence_ms(), 2040);
    REQUIRE_MESSAGE(mid.error.ok(), mid.error.code << ": " << mid.error.message);
    REQUIRE(mid.rows.size() == 20);
    CHECK(mid.total_rows == 5000);
    CHECK(mid.truncated);
    CHECK(mid.next_cursor == std::optional<uint64_t>(2060));
    for (uint64_t i = 0; i < 20; ++i) CHECK(mid.rows[i][0] == 2040 + i);

    // Cursor at or past the end returns an empty page with total_rows intact.
    for (uint64_t off : {uint64_t(250000), uint64_t(300000)}) {
        QueryResult past = store->query(ordered, 100, default_query_silence_ms(), off);
        REQUIRE_MESSAGE(past.error.ok(), past.error.code << ": " << past.error.message);
        CHECK(past.rows.empty());
        CHECK(past.total_rows == 250000);
        CHECK_FALSE(past.truncated);
        CHECK_FALSE(past.next_cursor.has_value());
    }

    // Empty result set.
    QueryResult empty = store->query("SELECT i FROM range(0) t(i)", 100, default_query_silence_ms(), 0);
    REQUIRE_MESSAGE(empty.error.ok(), empty.error.code << ": " << empty.error.message);
    CHECK(empty.rows.empty());
    CHECK(empty.total_rows == 0);
    CHECK_FALSE(empty.truncated);
    CHECK_FALSE(empty.next_cursor.has_value());
}

namespace {

constexpr char kScanMarker[] = "/loader-outputs/scan_python/run-1/marker.txt";

std::string scan_workspace(const std::string& name) {
    const std::string ws = fresh_dir(name);
    write_text(ws + "/scan.csv", "x\n1\n2\n");
    write_bytes(ws + "/scan.npy", make_npy("{'descr': '<f4', 'fortran_order': False, 'shape': (2, 2), }",
                                            raw(std::vector<float>{1, 2, 3, 4})));
    write_text(ws + "/loaders/scan_table.loader.toml",
               "caliper_loader = 0\n[loader]\nid = 'scan_table'\n[input]\npath = 'scan.csv'\n"
               "[[output]]\nname = 'scan_table'\nmode = 'table'\n");
    write_text(ws + "/loaders/scan_tensor.loader.toml",
               "caliper_loader = 0\n[loader]\nid = 'scan_tensor'\n[input]\npath = 'scan.npy'\n"
               "[[output]]\nname = 'scan_tensor'\n[[output.transform]]\nop = 'reduce'\naxis = 1\nfn = 'sum'\n");
    write_text(ws + "/loaders/scan_python.loader.toml",
               "caliper_loader = 0\n[loader]\nid = 'scan_python'\n[input]\npath = 'scan.csv'\nreader = 'python'\n"
               "[reader]\nscript = 'scan.py'\n[[output]]\nname = 'scan_python'\ntable = 'values'\n");
    TestStore store = open_store(ws);
    REQUIRE(store->get("scan_python").error.ok());
    REQUIRE(store->sources().size() == 2);
    write_text(ws + kScanMarker, "x");
    return ws;
}

void check_scan_outputs(TestStore& store) {
    const std::string& ws = store->workspace();
    CHECK(read_bytes(ws + kScanMarker) == std::vector<uint8_t>{'x'});
    CHECK(store->list().size() == 3);
    CHECK(store->get("scan_python").error.ok());
    CHECK(store->get("scan_table").error.ok());
    CHECK(store->get("scan_tensor").error.ok());
    CHECK(store->sources().size() == 2);
    CHECK(store->describe("table:scan_table").source.rows == 2);
    CHECK(store->query("SELECT x FROM scan_table ORDER BY x").rows == json::parse("[[1], [2]]"));
    CHECK(fs::is_regular_file(fs::path(ws) / "tensors/scan_tensor.npy"));
    const TensorResult values = store->load_tensor("tensor:scan_tensor");
    CHECK_MESSAGE(values.error.ok(), values.error.message);
    if (values.error) return;
    REQUIRE(values.tensor.shape() == std::vector<int64_t>{2});
    CHECK(values.tensor.element(0) == 3);
    CHECK(values.tensor.element(1) == 7);
}

void change_scan_database(const std::string& ws, const std::string& sql) {
    std::unique_ptr<detail::Db> db;
    detail::DbOptions options;
    options.allowed_directories = {ws};
    REQUIRE(detail::Db::open(ws + "/workspace.duckdb", options, &db).ok());
    Error e = db->execute(sql);
    REQUIRE_MESSAGE(e.ok(), e.message);
}

void check_scan_error(const Error& error, const fs::path& path) {
    CHECK(error.code == "loader.io");
    CHECK(fs::u8path(error.where) == path);
    CHECK_FALSE(error.message.empty());
}

}  // namespace

TEST_CASE("a failed loader folder scan preserves the index and outputs") {
    const std::string ws = scan_workspace("scan_folder");
    const fs::path loaders = fs::path(ws) / "loaders";
    const fs::path saved = fs::path(ws) / "saved-loaders";
    auto block_scan = [&] {
        fs::rename(loaders, saved);
        write_text(loaders.string(), "file");
        REQUIRE(fs::is_regular_file(loaders));
    };

    SUBCASE("open") {
        SUBCASE("sync") { REQUIRE(fs::exists(fs::path(ws) / "workspace.duckdb")); }
        SUBCASE("rebuild after loss of the database") { REQUIRE(fs::remove(fs::path(ws) / "workspace.duckdb")); }
        block_scan();
        {
            StoreOpen opened = LoaderStore::open(ws);
            check_scan_error(opened.error, loaders);
            CHECK_FALSE(opened.store);
        }
        fs::remove(loaders);
        fs::rename(saved, loaders);
        TestStore store = open_store(ws);
        check_scan_outputs(store);
    }

    SUBCASE("rebuild") {
        TestStore store = open_store(ws);
        const auto records = store->list();
        const auto sources = store->sources();
        block_scan();
        check_scan_error(store.writer.rebuild(), loaders);
        check_scan_outputs(store);

        // A failed scan must also preserve the run status and the storage of each output.
        const auto kept_records = store->list();
        const auto kept_sources = store->sources();
        REQUIRE(kept_records.size() == records.size());
        REQUIRE(kept_sources.size() == sources.size());
        for (std::size_t i = 0; i < records.size(); ++i)
            caliper_test::check_loader_row(kept_records[i], records[i]);
        for (std::size_t i = 0; i < sources.size(); ++i)
            caliper_test::check_loader_row(kept_sources[i], sources[i]);
    }
}

TEST_CASE("a missing loaders folder gives an empty list") {
    const std::string ws = fresh_dir("scan_missing");
    TestStore store = open_store(ws);
    REQUIRE(fs::remove(fs::path(ws) / "loaders"));
    REQUIRE(store.writer.rebuild().ok());
    CHECK(store->list().empty());
    CHECK(store->sources().empty());
}

TEST_CASE("a recipe read failure stops the rebuild before any removal") {
    const std::string ws = scan_workspace("scan_recipe");
    TestStore store = open_store(ws);
    std::string id;
    SUBCASE("indexed loader") { id = "scan_python"; }
    SUBCASE("a name outside the index with kept outputs") { id = "old name"; }
    const std::string recipe = ws + "/loaders/" + id + ".loader.toml";
    const std::string kept = ws + "/loader-outputs/" + id + "/run-1/marker.txt";
    write_text(kept, "x");
    write_text(recipe, std::string(kMaxLoaderText + 1, ' '));
    const Error error = store.writer.rebuild();
    CHECK(error.code == "loader.too_large");
    CHECK(fs::u8path(error.where) == fs::path(recipe));
    CHECK(read_bytes(kept) == std::vector<uint8_t>{'x'});
    check_scan_outputs(store);
}

TEST_CASE("sync reads the recipes before it removes a missing loader") {
    const std::string ws = scan_workspace("scan_sync_recipe");
    const fs::path loaders = fs::path(ws) / "loaders";
    fs::rename(loaders / "scan_tensor.loader.toml", loaders / "saved");
    const fs::path recipe = loaders / "extra.loader.toml";
    write_text(recipe.string(), std::string(kMaxLoaderText + 1, ' '));
    {
        StoreOpen opened = LoaderStore::open(ws);
        CHECK_FALSE(opened.store);
        CHECK(opened.error.code == "loader.too_large");
        CHECK(fs::u8path(opened.error.where) == recipe);
    }
    fs::remove(recipe);
    fs::rename(loaders / "saved", loaders / "scan_tensor.loader.toml");
    TestStore store = open_store(ws);
    check_scan_outputs(store);
}

TEST_CASE("a failed schema query stops the open before the store rebuilds the index") {
    const std::string ws = scan_workspace("scan_schema");
    write_text(ws + "/scan.csv", "x\n9\n");
    // DuckDB resolves count(*) as count_star(). Fail the schema probe on reopen.
    change_scan_database(ws, "CREATE MACRO count_star() AS error('schema read failed')");
    {
        StoreOpen opened = LoaderStore::open(ws);
        CHECK_FALSE(opened.store);
        check_scan_error(opened.error, fs::path(ws) / "workspace.duckdb");
        CHECK(opened.error.message.find("schema read failed") != std::string::npos);
    }
    change_scan_database(ws, "DROP MACRO count_star");
    TestStore store = open_store(ws);
    check_scan_outputs(store);
}

TEST_CASE("a failed derived tensor query keeps the files of the rebuilt sources") {
    const std::string ws = scan_workspace("scan_derived");
    // The column accepts Boolean inserts, but DuckDB cannot use a union as a WHERE condition.
    change_scan_database(ws, "ALTER TABLE caliper.sources ALTER derived TYPE UNION(flag BOOLEAN, other VARCHAR)");
    TestStore store = open_store(ws);
    REQUIRE(store->query("SELECT id FROM caliper.sources WHERE kind = 'table'").error.ok());
    REQUIRE_FALSE(store->query("SELECT id FROM caliper.sources WHERE derived").error.ok());
    check_scan_error(store.writer.rebuild(), fs::path(ws) / "workspace.duckdb");
    check_scan_outputs(store);
}

TEST_CASE("an incomplete list of sources cannot remove a loader or replace its outputs") {
    const std::string ws = scan_workspace("scan_sources");
    change_scan_database(ws, "ALTER TABLE caliper.sources RENAME warnings TO old_warnings");
    {
        TestStore store = open_store(ws);
        Error e;
        SUBCASE("rebuild") { e = store.writer.rebuild(); }
        SUBCASE("remove") { e = store.writer.remove("scan_tensor"); }
        SUBCASE("run") { e = store.writer.run("scan_tensor").error; }
        check_scan_error(e, fs::path(ws) / "workspace.duckdb");
    }
    change_scan_database(ws, "ALTER TABLE caliper.sources RENAME old_warnings TO warnings");
    TestStore store = open_store(ws);
    check_scan_outputs(store);
}
