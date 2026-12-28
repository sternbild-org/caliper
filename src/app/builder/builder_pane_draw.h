// BuilderPaneView owns the layout rule, chat callback and frame appearance of one pane.
// The frame thread creates the frame with the rest of the draw state on first use.
#pragma once

#include "app/builder/builder_pane_layout.h"

#include <functional>
#include <utility>

namespace caliper_host {

class BuilderPaneView {
public:
    class Frame;
    using LayoutRule = std::function<BuilderPaneLayout(const BuilderPaneLayoutInput& in, float text_scale)>;
    void set_layout_rule(LayoutRule rule) { layout_rule_ = std::move(rule); }
    void set_chat(bool open, std::function<void(const BlueprintRect&)> draw);
    BuilderPaneLayout layout(BuilderPaneLayoutInput in, float text_scale) const;
    bool has_chat_draw() const { return bool(chat_draw_); }
    void draw_chat(const BlueprintRect& rect) const { chat_draw_(rect); }

private:
    bool chat_open_ = false;
    std::function<void(const BlueprintRect&)> chat_draw_;
    LayoutRule layout_rule_;
};

}  // namespace caliper_host
