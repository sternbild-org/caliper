// BuilderItems records the rectangles of the bar, pane and graph for one frame.
// The frame thread supplies the names and clears each region before it draws that region.
#pragma once

#include "app/builder/builder_pane_layout.h"

#include <map>
#include <string>
#include <vector>

namespace caliper_host {

class BuilderItems {
public:
    const std::string& put(const std::string& name, const BlueprintRect& rect);
    const BlueprintRect* find(const std::string& name) const;
    std::vector<std::string> names() const;
    void clear();
    void clear_bar();
    void clear_body();

private:
    std::map<std::string, BlueprintRect> rects_;
};

}  // namespace caliper_host
