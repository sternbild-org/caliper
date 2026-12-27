// A table can use the same text for a label and for a nonfinite number.
#include "runtime/blueprint_runtime/blueprint_source_diagnosis.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

TEST_CASE("a nonfinite table value identifies the numeric column even when a label has the same text") {
    caliper_builder::SlotData slot;
    slot.kind = caliper_builder::SlotData::Kind::table;
    slot.binding = "metrics";
    slot.columns = {{"label", "VARCHAR"}, {"loss", "DOUBLE"}};
    slot.values = nlohmann::json::array({{"NaN", "NaN"}});
    std::vector<std::string> empty, nonfinite;
    caliper_host::scan_slot_data({}, slot, empty, nonfinite);
    CHECK(empty.empty());
    REQUIRE(nonfinite.size() == 1);
    CHECK(nonfinite.front() == "metrics.loss");
}
