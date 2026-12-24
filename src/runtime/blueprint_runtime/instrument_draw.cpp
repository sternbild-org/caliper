// The frame thread draws the run status above the panels. The caller retains
// the page load across frames, including a stopped run's terminal cover.
#include "runtime/blueprint_runtime/instrument_draw.h"
#include "runtime/loading/view_loading.h"

#include <imgui_internal.h>

namespace caliper_host {

InstrumentDraw draw_instrument(BlueprintRuntime& runtime, ProjectLoading& load, ImRect area,
                               const BlueprintLook& look, const std::optional<LoadSurface>& status,
                               const LoadFacts& facts, bool group_panel_loading, const InstrumentWindow& window) {
    const ImRect full_area = area;
    const bool page_cover = !window.building && runtime.page_covered();
    ProjectLoading::strip(area, status ? &*status : nullptr, window.readout, page_cover ? nullptr : window.hint);
    ViewLoading loading(!window.building, page_cover);
    if (window.content) window.content(area, loading);
    else runtime.draw(area, look);
    const bool waiting = loading.gate() && !loading.gate()->complete();
    if (waiting) runtime.collect_loading_sources();
    // A browser slice can yield before publication, and a texture can still await upload
    // with every source ready. Only visible panels take part in the replacement draw.
    const auto pending_ui = [&] {
        for (const auto& [id, rect] : runtime.last_draw_links().panel_content_rects) {
            const auto ui = runtime.ui_panel_output(id);
            // An unmarked retained frame is complete while newer data arrives.
            if (ui && (ui->held_mark || (ui->loading && !ui->kept_last_good_frame))) return true;
        }
        return false;
    };
    if (!window.building && (runtime.page_covered() || (group_panel_loading && (waiting || pending_ui())))) {
        // A panel can wait for its first frame before it reports a specific stage.
        caliper::LoadStage stage =
            loading.stage().value_or(caliper::LoadStage{caliper::LoadStageId::frame, "Waiting for the first frame"});
        // A panel with a busy loader has no source states to report. Its page still waits for sources.
        if (stage.id == caliper::LoadStageId::frame && runtime.waiting_for_sources())
            stage = {caliper::LoadStageId::sources, "Receiving sources"};
        const LoadSurface surface = load.report(stage, facts, status);
        // A stopped run replaces the status strip. A pause can still allow evaluation.
        const bool replace_strip = surface.stopped && !window.readout && !window.guide;
        ProjectLoading::cover(replace_strip ? full_area : area, surface, window.guide);
        return surface.stopped && !surface.can_evaluate
            ? InstrumentDraw::terminal_cover : InstrumentDraw::loading_cover;
    }
    // Keep the cover until linked panels can read the final scan result.
    if (page_cover || group_panel_loading)
        if (const auto surface = load.settle_scan()) {
            ProjectLoading::cover(area, *surface, window.guide);
            return InstrumentDraw::loading_cover;
        }
    const bool complete = !window.building && !loading.has_status();
    if (window.finish) window.finish(complete);
    else (void)load.end(complete);
    return InstrumentDraw::instrument;
}

}  // namespace caliper_host
