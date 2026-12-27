// The panel source resolves replay data from isolated inputs or a caller's snapshot.
#include "runtime/blueprint_runtime/blueprint_replay_source.h"

#include "core/session/history.h"
#include "core/session/values.h"

namespace caliper_host {
namespace blueprint = caliper_builder::blueprint;

ReplayPanelSource::ReplayPanelSource(const std::map<std::string, const caliper_builder::PanelData*>& fallback,
                                     const caliper_builder::BlueprintCheckOptions& opts,
                                     caliper_builder::ValueStore* rv,
                                     caliper_builder::StepHistorySource* rh,
                                     caliper_builder::DataSources* sources)
    : fallback_(fallback), opts_(opts), rv_(rv), rh_(rh), sources_(sources) {}

caliper_builder::ChainContext ReplayPanelSource::context() const {
    caliper_builder::ChainContext cc;
    cc.values = rv_;
    cc.history = rh_;
    if (rh_) {
        const caliper_builder::CursorState cur = rh_->cursor();
        cc.cursor_step = cur.step;
        cc.cursor_live = cur.live;
    }
    return cc;
}

caliper_builder::PanelData ReplayPanelSource::resolve(const blueprint::Blueprint& bp, std::string_view panel_id) {
    if (opts_.resolve_panel) return opts_.resolve_panel(bp, panel_id, context());
    const auto it = fallback_.find(std::string(panel_id));
    if (it != fallback_.end() && it->second) return *it->second;
    caliper_builder::PanelData empty;
    empty.panel = std::string(panel_id);
    if (const blueprint::Panel* p = bp.find_panel(panel_id)) empty.primitive = p->primitive;
    return empty;
}

std::uint64_t ReplayPanelSource::generation(const blueprint::Blueprint& bp, std::string_view panel_id) {
    if (opts_.panel_generation) return opts_.panel_generation(bp, panel_id, context());
    if (opts_.resolve_panel) {
        std::uint64_t h = 14695981039346656037ull;
        auto mix = [&](std::uint64_t v) {
            h ^= v;
            h *= 1099511628211ull;
        };
        if (rv_) {
            for (const auto& [k, v] : rv_->version_snapshot()) {
                mix(static_cast<std::uint64_t>(k.kind));
                mix(v);
            }
        }
        if (rh_) {
            const caliper_builder::CursorState c = rh_->cursor();
            mix(static_cast<std::uint64_t>(c.step));
            mix(static_cast<std::uint64_t>(c.live ? 1 : 0));
        }
        return h == 0 ? 1ull : h;
    }
    return 0;
}

}  // namespace caliper_host
