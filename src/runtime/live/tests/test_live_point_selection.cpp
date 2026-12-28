// A polygon and a linked item select the same sample through its source rows.
#include "runtime/live/live_point_selection.h"

#include <caliper/live_net.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <vector>

namespace caliper_live_views {

TEST_CASE("point selection maps sample indices to rows and clears once") {
    // The sample has two points from source rows 10 and 12.
    const caliper_live::PayloadAxis rows{"points", 10, 2, 2, 2};
    PointSelection selection;
    const auto detail = selection.select_polygon({-1, -1, 1, 1}, {0, 0, 2, 0, 2, 2, 0, 2}, &rows);
    CHECK(detail == R"({"indices":[1],"row_ids":[12]})");
    CHECK((selection.flags() == std::vector<uint8_t>{0, 1}));
    CHECK(selection.count() == 1);
    const auto first = selection.version();

    selection.select_linked(2, {10}, &rows);
    CHECK((selection.flags() == std::vector<uint8_t>{1, 0}));
    CHECK(selection.count() == 1);
    CHECK(selection.version() == first + 1);

    selection.clear();
    CHECK(selection.flags().empty());
    CHECK(selection.count() == 0);
    CHECK(selection.version() == first + 2);
    selection.clear();
    CHECK(selection.version() == first + 2);
}

TEST_CASE("a point selection keeps the full sample when the event index list is truncated") {
    // One more point than the wire protocol permits in each list.
    constexpr auto limit = CALIPER_NET_MAX_EVENT_INDICES;
    const std::vector<float> points(2 * (limit + 1), 1.0f);
    PointSelection selection;
    const auto event = nlohmann::json::parse(selection.select_polygon(points, {0, 0, 2, 0, 2, 2, 0, 2}, nullptr));

    CHECK(event.at("truncated") == true);
    CHECK(event.at("indices").size() == limit);
    CHECK(event.at("row_ids") == event.at("indices"));
    CHECK(selection.count() == limit + 1);
    REQUIRE(selection.flags().size() == limit + 1);
    CHECK(selection.flags().back() == 1);
}

}  // namespace caliper_live_views
