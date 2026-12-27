// The mode bar and graph use the same snapshot during a frame.
#include "app/builder/builder_graph_view.h"

#include "app/builder/builder_items.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

namespace caliper_host {

void BuilderGraphView::leave() {
    state_.dragging_nodes = false;
    state_.layout_applied = false;
}

void BuilderGraphView::open_add(const BuilderItems& items) {
    state_.open_add_popup_next = true;
    if (const auto* rect = items.find("graph:add")) {
        state_.add_popup_x = rect->x;
        state_.add_popup_y = rect->bottom() + 2.0f;
    }
}

NodeEditorBarResult BuilderGraphView::bar(const BlueprintRect& canvas, const BlueprintLook& look, bool graph_mode,
                                          const caliper_builder::OpenBlueprint* open, const nlohmann::json& pieces,
                                          std::uint64_t revision, const BuilderPort& port, BuilderItems& items) {
    size_t node_count = 0;
    size_t edge_count = 0;
    const bool has_saved_layout = open && blueprint_has_node_editor_layout(open->blueprint);
    if (graph_mode && port.ready()) {
        live_ = port.live_snapshot();
    } else {
        live_ = NodeEditorLiveSnapshot{};
    }
    if (graph_mode && open) {
        state_.ensure_projected(open->blueprint, open->text, &pieces, revision, look.text_scale,
                                open->document_id, open->id.value_or(""));
        node_count = state_.model.nodes.size();
        edge_count = state_.model.edges.size();
    }
    return draw_node_editor_mode_bar(canvas, look, graph_mode, node_count, edge_count, items, has_saved_layout,
                                     live_.attached ? &live_ : nullptr);
}

void BuilderGraphView::draw(const BlueprintRect& rect, const BlueprintLook& look, const caliper_builder::OpenBlueprint* open,
                            const nlohmann::json& pieces, std::uint64_t revision, const BuilderSelection& focus,
                            const NodeEditorCallbacks& callbacks, BuilderItems& items) {
    const auto* bp = open ? &open->blueprint : nullptr;
    const std::string text = open ? open->text : std::string();
    const std::uint64_t doc_id = open ? open->document_id : 0;
    const std::string open_id = open ? open->id.value_or("") : std::string();
    draw_node_editor_graph(state_, bp, text, &pieces, revision, rect, look, focus.panel(), focus.source(),
                           callbacks, items, doc_id, open_id, live_.attached ? &live_ : nullptr);
}

}  // namespace caliper_host
