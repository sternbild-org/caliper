#include "core/stores/artifact_store.h"

#include "core/stores/duckdb_config.h"   // explicit threads/memory_limit (§11)
#include "core/stores/store_lock.h"
#include "protocol/env_gen.h"
#include "protocol/base/sha256.h"

#include <duckdb.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace caliper_host {

// All state behind the pimpl so no DuckDB type escapes the header. One
// connection, one lock — every public method takes the lock, so calls from
// job threads serialize (artifacts.v1 contract).
struct ArtifactStore::Impl {
    std::unique_ptr<duckdb::DuckDB>     db;
    std::unique_ptr<duckdb::Connection> con;
    StoreLock lock;

    fs::path blob_dir;   // <root>/artifacts
    bool     opened = false;

    // Backing storage for the C ABI's "host-owned string, valid until the
    // next call" contract (path_of thunk in ../../runtime/instrument_host/host_services.cpp returns
    // .c_str() of this).
    std::string last_path;

    // ts source: milliseconds, strictly monotonic per process so that two
    // puts in the same millisecond still order correctly for name->newest.
    int64_t last_ts = 0;
    int64_t next_ts() {
        int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
        last_ts = (now > last_ts) ? now : last_ts + 1;
        return last_ts;
    }

    // Caller holds the lock. Resolve a digest-or-name to a digest; empty if unknown.
    std::string resolve(const std::string& key) {
        if (!opened) return {};
        // A digest identifies the bytes. Only a name can change over time.
        for (const char* query : {"SELECT digest FROM artifacts WHERE digest = $1 LIMIT 1",
                                  "SELECT digest FROM artifacts WHERE name = $1 ORDER BY ts DESC LIMIT 1"}) {
            auto stmt = con->Prepare(query);
            if (stmt->HasError()) return {};
            auto r = stmt->Execute(key.c_str());
            if (!r || r->HasError()) return {};
            auto chunk = r->Fetch();
            if (chunk && chunk->size()) return chunk->GetValue(0, 0).ToString();
        }
        return {};
    }
};

ArtifactStore::ArtifactStore() : impl_(std::make_unique<Impl>()) {}
ArtifactStore::~ArtifactStore() = default;

bool ArtifactStore::open(const std::string& root_dir) {
    const StoreLock::Hold hold(impl_->lock);

    std::error_code ec;
    impl_->blob_dir = fs::path(root_dir) / "artifacts";
    fs::create_directories(impl_->blob_dir, ec);
    if (ec) return false;

    try {
        std::string db_path = (fs::path(root_dir) / "artifacts.duckdb").string();
        duckdb::DBConfig cfg;
        duckdb_apply_resolved_limits(
            "ARTIFACTS", caliper_env::kDuckdbArtifactsThreads,
            caliper_env::kDuckdbArtifactsMemoryLimit, kArtifactsDuckDBLimits,
            [&](int64_t n) { cfg.SetOptionByName("threads", duckdb::Value::BIGINT(n)); },
            [&](const std::string& m) { cfg.SetOptionByName("memory_limit", duckdb::Value(m)); });
        impl_->db  = std::make_unique<duckdb::DuckDB>(db_path.c_str(), &cfg);
        impl_->con = std::make_unique<duckdb::Connection>(*impl_->db);
    } catch (...) {
        return false;
    }

    auto r = impl_->con->Query(
        "CREATE TABLE IF NOT EXISTS artifacts ("
        "digest VARCHAR, name VARCHAR, run BIGINT, len BIGINT, ts BIGINT)");
    impl_->opened = r && !r->HasError();
    return impl_->opened;
}

void ArtifactStore::close() {
    const StoreLock::Hold hold(impl_->lock);
    impl_->con.reset();
    impl_->db.reset();
    impl_->opened = false;
}

bool ArtifactStore::put(const std::string& name, const void* bytes,
                        uint64_t len, uint64_t run, char out_digest[65]) {
    if (!bytes || !out_digest) return false;
    const StoreLock::Hold hold(impl_->lock);
    if (!impl_->opened) return false;

    std::string digest = sha256_hex(bytes, static_cast<size_t>(len));

    // Dedup: the blob file is written only if this content is new. Write via
    // a temp name + rename so a crash mid-write can't leave a half blob
    // claiming a valid digest (same atomic recipe as the MNIST cache).
    fs::path blob = impl_->blob_dir / digest;
    std::error_code ec;
    const bool present = fs::exists(blob, ec);
    if (ec) return false;
    if (!present) {
        fs::path tmp = blob;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out.write(static_cast<const char*>(bytes),
                      static_cast<std::streamsize>(len));
            if (!out) {
                fs::remove(tmp, ec);
                return false;
            }
        }
        fs::rename(tmp, blob, ec);
        if (ec) {
            fs::remove(tmp, ec);
            return false;
        }
    }

    // Every put records an index row: names are history, newest wins.
    auto stmt = impl_->con->Prepare(
        "INSERT INTO artifacts VALUES ($1, $2, $3, $4, $5)");
    if (stmt->HasError()) return false;
    auto r = stmt->Execute(digest.c_str(), name.c_str(),
                           static_cast<int64_t>(run),
                           static_cast<int64_t>(len), impl_->next_ts());
    if (!r || r->HasError()) return false;

    std::memcpy(out_digest, digest.c_str(), 65);
    return true;
}

std::string ArtifactStore::path_of(const std::string& digest_or_name) {
    const StoreLock::Hold hold(impl_->lock);
    std::string digest = impl_->resolve(digest_or_name);
    if (digest.empty()) return {};
    fs::path blob = impl_->blob_dir / digest;
    std::error_code ec;
    if (!fs::exists(blob, ec)) return {};
    impl_->last_path = blob.string();
    return impl_->last_path;
}

bool ArtifactStore::exists(const std::string& digest_or_name) {
    const StoreLock::Hold hold(impl_->lock);
    std::string digest = impl_->resolve(digest_or_name);
    std::error_code ec;
    return !digest.empty() && fs::exists(impl_->blob_dir / digest, ec);
}

std::vector<std::string> ArtifactStore::by_run(uint64_t run) {
    const StoreLock::Hold hold(impl_->lock);
    std::vector<std::string> out;
    if (!impl_->opened) return out;
    auto stmt = impl_->con->Prepare(
        "SELECT DISTINCT digest FROM artifacts WHERE run = $1");
    if (stmt->HasError()) return out;
    auto r = stmt->Execute(static_cast<int64_t>(run));
    if (!r || r->HasError()) return out;
    while (auto chunk = r->Fetch()) {
        for (duckdb::idx_t i = 0; i < chunk->size(); i++)
            out.push_back(chunk->GetValue(0, i).ToString());
    }
    return out;
}

}  // namespace caliper_host
