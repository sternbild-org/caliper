#pragma once
// Compare the saved loader and source rows. The catalog omits the storage fields.
#include <core/loaders/loaded_source.h>
#include <core/loaders/store.h>

#include <doctest/doctest.h>

namespace caliper_test {

inline void check_loader_row(const caliper_builder::LoaderRecord& actual,
                             const caliper_builder::LoaderRecord& expected) {
    CHECK(actual.id == expected.id);
    CHECK(actual.title == expected.title);
    CHECK(actual.recipe == expected.recipe);
    CHECK(actual.created_at == expected.created_at);
    CHECK(actual.updated_at == expected.updated_at);
    CHECK(actual.last_run_at == expected.last_run_at);
    CHECK(actual.last_status == expected.last_status);
    CHECK(actual.last_error_code == expected.last_error_code);
    CHECK(actual.last_error_message == expected.last_error_message);
}

inline void check_loader_row(const caliper_builder::LoadedSource& actual,
                             const caliper_builder::LoadedSource& expected) {
    CHECK(actual.to_json() == expected.to_json());
    CHECK(actual.table_mode == expected.table_mode);
    CHECK(actual.tensor == expected.tensor);
    CHECK(actual.data_file == expected.data_file);
    CHECK(actual.data_offset == expected.data_offset);
    CHECK(actual.derived == expected.derived);
}

}  // namespace caliper_test
