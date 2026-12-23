#pragma once
// The session builds the first catalog when it opens the workspace. Each
// writer builds its replacement after the last write. Only the drain can
// publish a revision. Catalog readers retain it without the database lock.
#include <core/catalog/catalog.h>
#include <core/loaders/loaded_source.h>
#include <core/loaders/store.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace caliper_builder {

struct LoaderCatalog {
    LoaderCatalog(std::vector<LoaderRecord> records, std::vector<LoadedSource> sources);

    std::map<std::string, StoreWriter::LoaderGet> loaders;
    std::map<std::string, std::vector<std::string>> outputs;
    std::map<std::string, CatalogEntry> entries;
};

class LoaderCatalogProvider : public CatalogProvider {
public:
    explicit LoaderCatalogProvider(LoaderStore& store);

    CatalogListResult list(const CatalogFilter& filter) override;
    CatalogDescribeResult describe(const std::string& id) override;
    CatalogSampleResult sample(const std::string& id, const CatalogSampleRequest& request) override;
    std::uint64_t revision() const override;

    std::shared_ptr<const LoaderCatalog> snapshot() const;
    void publish(std::shared_ptr<const LoaderCatalog> catalog);

    // The catalog entry of a loader output.
    static CatalogEntry entry_of(const LoadedSource& source);

private:
    LoaderStore& store_;
    std::shared_ptr<const LoaderCatalog> catalog_;
    std::atomic<std::uint64_t> revision_{1};
};

// The text of an SQL identifier in double quotes, with quotes doubled.
std::string quote_sql_identifier(const std::string& name);

}  // namespace caliper_builder
