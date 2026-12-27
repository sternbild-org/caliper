// The layout rule and chat callback belong to the pane view.
#include "app/builder/builder_pane_draw.h"

#include "app/builder/builder_controls.h"
#include "app/builder/builder_pane_internal.h"

#include <utility>

namespace caliper_host {

void BuilderPaneView::Frame::begin(const BlueprintLook& look) {
    look_ = look;
    metrics_ = BuilderPaneMetrics::for_text_scale(look.text_scale);
}

float BuilderPaneView::Frame::mono_h() const {
    return builder_controls::extent(look_.mono, look_.mono_size, "Ag").y;
}

BuilderPaneLayout BuilderPaneView::layout(BuilderPaneLayoutInput in, float text_scale) const {
    in.chat = chat_open_ && chat_draw_;
    if (layout_rule_) return layout_rule_(in, text_scale);
    return compute_builder_pane_layout(in, BuilderPaneMetrics::for_text_scale(text_scale));
}

void BuilderPaneView::set_chat(bool open, std::function<void(const BlueprintRect&)> draw) {
    chat_open_ = open;
    chat_draw_ = std::move(draw);
}

}  // namespace caliper_host
