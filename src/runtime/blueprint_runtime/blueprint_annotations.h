#pragma once
// Annotations, legends and bound texts in the blueprint runtime
// (design/instrument-interface.md, Annotations and Markers, Legends and
// Scale Bars, Bound Text).
//
// draw_plot_annotations() draws a 2-D panel's thresholds, bands, markers and
// labels in data units inside its ImPlot plot; draw_panel_overlays() draws
// what lies over a whole panel after it: its legend and the placed labels
// (label_layout.h). A scene panel's thresholds and bands go to its
// BlueprintScene as overlay batches (blueprint_entities.h). Defined in
// blueprint_annotations.cpp.
#include "runtime/blueprint_runtime/blueprint_live_host.h"

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <vector>

namespace caliper_host {

// Plot annotations and bound text use one set of values for the draw. A preview or
// a panel that still uses a panel source gets those values from the live host.
class AnnotationInput {
public:
    AnnotationInput(const BlueprintFrameInput& frame, const caliper_builder::TextColumns* columns = nullptr)
        : published_(&frame), columns_(columns) {}
    AnnotationInput(const BlueprintLiveHost& host, const caliper_builder::TextColumns* columns = nullptr)
        : live_(&host), columns_(columns) {}

    nlohmann::json value(const caliper_builder::blueprint::Reference& ref) const;
    nlohmann::json kept(const std::string& source) const;
    void pick(const std::string& panel, const std::string& id, double x, double y) const;

private:
    const BlueprintFrameInput* published_ = nullptr;
    const BlueprintLiveHost* live_ = nullptr;
    const caliper_builder::TextColumns* columns_ = nullptr;
};

// Inside the current ImPlot plot of a 2-D panel, between BeginPlot and
// EndPlot.
void draw_plot_annotations(const caliper_builder::blueprint::Panel& panel, const AnnotationInput& host);

// Over the panel's content rectangle, after the panel draws.
void draw_panel_overlays(const caliper_builder::blueprint::Panel& panel, const ImRect& content, const BlueprintLook& look,
                         const BlueprintLiveHost& host);

// The annotations of a scene panel that can draw now, in blueprint order: a mark
// whose point, item or value has no value yet (a selection before the first
// pick) is left out. The runtime maps them through the scene's data box
// (apply_annotation_marks() in blueprint_prepare.h).
std::vector<SceneAnnotationMark> scene_annotation_marks(const caliper_builder::blueprint::Panel& panel,
                                                        const AnnotationInput& host);

// The value of each field of a bound text, by name.
std::map<std::string, nlohmann::json> blueprint_bound_text_values(const caliper_builder::blueprint::BoundText& text,
                                                                const AnnotationInput& host);
// A bound text formatted with the values of its fields and the `extra`
// values (such as a text panel's `value`); empty when the format does not
// parse.
std::string blueprint_bound_text_string(const caliper_builder::blueprint::BoundText& text, const AnnotationInput& host,
                                   const std::map<std::string, nlohmann::json>& extra = {});

}  // namespace caliper_host
