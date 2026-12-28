// Selection payloads retain key order and distinguish numeric keys from labels.
#include "runtime/interface_engine/ui_pick_value.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

TEST_CASE("a pick keeps the first instance of each distinct key through JSON") {
    const nlohmann::json input = {{"keys", {7.0, "7", 7, 2.5}}};
    auto pick = caliper_ui::ui_pick_data_from_json(input);
    caliper_ui::normalize_ui_pick_data(pick, "rows");
    const auto output = caliper_ui::ui_pick_data_to_json(pick);
    CHECK(output.at("keys") == nlohmann::json::array({7, "7", 2.5}));
    CHECK(output.at("key") == 7);
    CHECK(output.at("index") == 7);
    CHECK(output.at("space") == "rows");
}
