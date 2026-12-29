// The pane and graph share the same names for hit tests.
#include "app/builder/builder_items.h"

namespace caliper_host {

const std::string& BuilderItems::put(const std::string& name, const BlueprintRect& rect) {
    return rects_.insert_or_assign(name, rect).first->first;
}

const BlueprintRect* BuilderItems::find(const std::string& name) const {
    const auto it = rects_.find(name);
    return it == rects_.end() ? nullptr : &it->second;
}

std::vector<std::string> BuilderItems::names() const {
    std::vector<std::string> out;
    for (const auto& kv : rects_) out.push_back(kv.first);
    return out;
}

void BuilderItems::clear() { rects_.clear(); }

void BuilderItems::clear_bar() {
    for (auto it = rects_.begin(); it != rects_.end();) {
        if (it->first.rfind("bar:", 0) == 0) it = rects_.erase(it);
        else ++it;
    }
}

// The page bar draws first. Keep its rectangles until the next bar pass.
void BuilderItems::clear_body() {
    for (auto it = rects_.begin(); it != rects_.end();) {
        if (it->first.rfind("bar:", 0) == 0 && it->first != "bar:canvas" && it->first != "bar:graph") ++it;
        else it = rects_.erase(it);
    }
}

}  // namespace caliper_host
