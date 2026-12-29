// Add item IDs to a selection before the network thread sends it.
#include "runtime/live/live_net_selection_map.h"

#include "caliper/live_net.h"
#include "runtime/live/live_net_source_internal.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live {

using caliper_net::Json;

namespace {

// The item space of dim `dim` of the source `source` ("" the first) in the
// view's offer, "" when the dim has none. With `dim` "", the last dim (the
// point dim of a points source).
std::string dim_space(const NetSelectionView& v, const std::string& source, const std::string& dim) {
    const Json* srcs = v.offer.find("sources");
    if (!srcs || !srcs->is_array()) return "";
    for (const Json& s : srcs->items()) {
        if (!source.empty() && str_or(s.find("name"), "") != source) continue;
        const Json* dims = s.find("dims");
        if (!dims || !dims->is_array() || dims->size() == 0) return "";
        if (dim.empty()) return str_or(dims->at(dims->size() - 1).find("items"), "");
        for (const Json& d : dims->items())
            if (str_or(d.find("name"), "") == dim) return str_or(d.find("items"), "");
        return "";
    }
    return "";
}

}  // namespace

// The keys `space`, `items` and `truncated` of a select event, from the
// view's item spaces and the payload axes of the snapshot it shows: the
// row_ids of points, the source rows (else columns) of a heatmap or an
// image, the steps of a series. A select that clears ("{}") clears the
// view's space. A view without an item space keeps its detail unchanged.
void add_selection_items(const NetSelectionView& v, Json* detail) {
    const std::string source = str_or(v.shown_data_view.find("source"), "");
    std::string space;
    std::vector<uint64_t> items;
    bool truncated = false;
    const size_t kMax = CALIPER_NET_MAX_EVENT_INDICES;
    auto take_range = [&](int64_t a, int64_t b, int64_t step) {
        if (step <= 0) step = 1;
        for (int64_t i = std::max<int64_t>(a, 0); i < b; i += step) {
            if (items.size() >= kMax) {
                truncated = true;
                break;
            }
            items.push_back((uint64_t)i);
        }
    };
    auto pair_of = [](const Json* p, int64_t* a, int64_t* b) {
        return p && p->is_array() && p->size() == 2 && p->at(0).get_i64(a) && p->at(1).get_i64(b);
    };
    int64_t a = 0, b = 0;
    if (v.kind == CALIPER_NET_KIND_SERIES) {
        space = str_or(v.offer.find("items"), "");
        if (pair_of(detail->find("steps"), &a, &b)) take_range(a, b, 1);
    } else if (v.kind == CALIPER_NET_KIND_POINTS) {
        space = dim_space(v, source, "");
        if (const Json* ids = detail->find("row_ids"); ids && ids->is_array())
            for (const Json& x : ids->items()) {
                uint64_t u = 0;
                if (!x.get_u64(&u)) continue;
                if (items.size() >= kMax) {
                    truncated = true;
                    break;
                }
                items.push_back(u);
            }
        std::sort(items.begin(), items.end());
        items.erase(std::unique(items.begin(), items.end()), items.end());
        if (const Json* t = detail->find("truncated"); t && t->is_bool() && t->as_bool()) truncated = true;
    } else if (v.kind == CALIPER_NET_KIND_HEATMAP || v.kind == CALIPER_NET_KIND_IMAGE) {
        // The axes as the view layer reads them: tile, rows, columns for a
        // mosaic, else rows and columns.
        const Json& ax = v.shown_axes;
        const bool mosaic = v.shown_tile.is_object() && ax.is_array() && ax.size() == 3;
        const size_t ri = mosaic ? 1 : 0, ci = mosaic ? 2 : 1;
        const std::string row_dim = ax.is_array() && ax.size() > ri ? str_or(ax.at(ri).find("dim"), "") : "";
        const std::string col_dim = ax.is_array() && ax.size() > ci ? str_or(ax.at(ci).find("dim"), "") : "";
        const std::string row_space = row_dim.empty() ? "" : dim_space(v, source, row_dim);
        const std::string col_space = col_dim.empty() ? "" : dim_space(v, source, col_dim);
        const bool rows = !row_space.empty();
        space = rows ? row_space : col_space;
        const Json* range = detail->find(rows ? "rows" : "cols");
        const int64_t step = int_or(ax.is_array() && ax.size() > (rows ? ri : ci)
                                        ? ax.at(rows ? ri : ci).find("step") : nullptr, 1);
        if (!space.empty() && pair_of(range, &a, &b)) take_range(a, b, step);
    }
    if (space.empty()) return;
    detail->set("space", space);
    Json arr = Json::array();
    for (uint64_t i : items) arr.push(i);
    detail->set("items", arr);
    if (truncated) detail->set("truncated", true);
}

}  // namespace caliper_live
