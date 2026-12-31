// BuilderGraphView owns the node editor and the live snapshot for one frame.
// The pane supplies the document, focus and actions. The graph can plan edits without a view.
#pragma once

#include "app/builder/builder_port.h"
#include "app/builder/builder_selection.h"
#include "app/builder/node_editor_draw.h"

namespace caliper_host {

class BuilderGraphView {
public:
    const NodeEditorSelection& selection() const { return state_.selection; }
    void request_node(const std::string& key) { state_.selection.request_node(key); }
    void request_clear() { state_.selection.request_clear(); }
    void set_positions_pending(bool pending) {
        state_.positions_pending = pending;
        // A refusal leaves the document unchanged, so projection alone cannot undo the preview.
        if (!pending) state_.layout_applied = false;
    }
    void reset_view() { state_.reset_view(); }
    void leave();
    void open_add(const BuilderItems& items);
    NodeEditorBarResult bar(const BlueprintRect& canvas, const BlueprintLook& look, bool graph_mode,
                            const caliper_builder::OpenBlueprint* open, const nlohmann::json& pieces,
                            std::uint64_t revision, const BuilderPort& port, BuilderItems& items);
    void draw(const BlueprintRect& rect, const BlueprintLook& look, const caliper_builder::OpenBlueprint* open,
              const nlohmann::json& pieces, std::uint64_t revision, const BuilderSelection& focus,
              const NodeEditorCallbacks& callbacks, BuilderItems& items);

private:
    NodeEditorState state_;
    NodeEditorLiveSnapshot live_;
};

}  // namespace caliper_host
