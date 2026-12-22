#pragma once
// A unit test of the store is the one writer of its store. This fixture keeps
// the write handle beside the store: `store->` reads, and `store.writer`
// writes. The writer goes first at the end, so the store can close.
#include <core/loaders/store.h>

#include <doctest/doctest.h>

#include <memory>
#include <string>

namespace store_test {

struct TestStore {
    std::unique_ptr<caliper_builder::LoaderStore> reads;
    caliper_builder::StoreWriter writer;

    caliper_builder::LoaderStore* operator->() { return reads.get(); }
    caliper_builder::LoaderStore& operator*() { return *reads; }
};

inline TestStore open_store(const std::string& ws, const caliper_builder::StoreOptions& options = {}) {
    caliper_builder::StoreOpen o = caliper_builder::LoaderStore::open(ws, options);
    REQUIRE_MESSAGE(o.error.ok(), o.error.code << ": " << o.error.message);
    auto writer = o.store->take_writer();
    REQUIRE(writer);
    return TestStore{std::move(o.store), std::move(*writer)};
}

}  // namespace store_test
