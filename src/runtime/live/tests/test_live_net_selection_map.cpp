// Check item identity and axis choice for the displayed snapshot.
#include "runtime/live/live_net_selection_map.h"

#include "caliper/live_net.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <initializer_list>

using caliper_net::Json;
using caliper_live::add_selection_items;

namespace {

Json indices(std::initializer_list<uint64_t> values) {
    Json result = Json::array();
    for (const auto value : values) result.push(value);
    return result;
}

}  // namespace

TEST_CASE("a view without an item space preserves the selection detail") {
    Json detail = Json::object_of({{"steps", indices({2, 5})}});
    const Json before = detail;
    add_selection_items({CALIPER_NET_KIND_SERIES, {}, {}, {}, {}}, &detail);
    CHECK(detail == before);
}

TEST_CASE("a mosaic selects source rows by the stride of the displayed row axis") {
    Json dims = Json::array();
    dims.push(Json::object_of({{"name", "y"}, {"items", "examples"}}));
    dims.push(Json::object_of({{"name", "x"}, {"items", "features"}}));
    Json sources = Json::array();
    sources.push(Json::object_of({{"name", "samples"}, {"dims", dims}}));
    const auto offer = Json::object_of({{"sources", sources}});
    const auto data = Json::object_of({{"source", "samples"}});
    Json axes = Json::array();
    axes.push(Json::object());
    axes.push(Json::object_of({{"dim", "y"}, {"step", 2}}));
    axes.push(Json::object_of({{"dim", "x"}}));
    Json detail = Json::object_of({{"rows", indices({1, 6})}});
    add_selection_items({CALIPER_NET_KIND_HEATMAP, offer, data, axes, Json::object()}, &detail);
    REQUIRE(detail.find("space"));
    CHECK(*detail.find("space") == Json("examples"));
    REQUIRE(detail.find("items"));
    CHECK(*detail.find("items") == indices({1, 3, 5}));
}
