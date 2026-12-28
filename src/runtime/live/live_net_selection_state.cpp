// Decode item IDs and publish each selection with its arrival sequence.
#include "runtime/live/live_net_selection_state.h"

#include "caliper/live_net.h"
#include "protocol/net/json.h"

#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;
using caliper_net::Json;

LinkedSelection NetSelectionState::decode(const wire::Selection& s) {
    LinkedSelection out;
    out.space = s.space;
    out.view = s.view.value_or("");
    for (const Json& x : s.items.items()) {
        uint64_t u = 0;
        if (x.get_u64(&u)) out.items.push_back(u);
    }
    out.truncated = s.truncated;
    out.details = s.details;
    out.details_error = s.details_error.value_or("");
    return out;
}

std::vector<ItemAxis> NetSelectionState::axes_for(const wire::Views& v) {
    std::vector<ItemAxis> axes;
    for (size_t i = 0; i < v.list.size() && i < v.views.size(); ++i) {
        const Json& entry = v.views.at(i);
        const std::string& name = v.list[i].name;
        if (const Json* it = entry.find("items"); it && it->is_string())
            axes.push_back({name, "", "", it->as_string()});
        for (const wire::SourceInfo& src : v.list[i].sources)
            for (const wire::DimInfo& d : src.dims)
                if (!d.items.empty()) axes.push_back({name, src.name, d.name, d.items});
    }
    return axes;
}

void NetSelectionState::publish(LinkedSelection selection) {
    if (selections_.size() >= CALIPER_NET_MAX_ITEM_SPACES && !selections_.count(selection.space)) return;
    selection.seq = ++sel_version_;
    selections_[selection.space] = std::move(selection);
}

void NetSelectionState::publish_axes(std::vector<ItemAxis> axes) {
    item_axes_ = std::move(axes);
}

void NetSelectionState::clear() {
    if (!selections_.empty()) ++sel_version_;
    selections_.clear();
    item_axes_.clear();
}

uint64_t NetSelectionState::copy_to(std::vector<LinkedSelection>* out) const {
    out->clear();
    for (const auto& kv : selections_) out->push_back(kv.second);
    return sel_version_;
}

}  // namespace caliper_live
