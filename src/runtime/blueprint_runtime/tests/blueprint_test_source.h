#pragma once
// Synthetic replay tests supply their own workspace, local values and input.
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <core/session/session.h>

namespace caliper_host {

using caliper_builder::PanelData;
namespace blueprint = caliper_builder::blueprint;

class SessionPanelSource : public BlueprintPanelSource {
public:
    explicit SessionPanelSource(caliper_builder::Session& session, caliper_builder::ResolveLimits limits = {});
    caliper_builder::PanelData resolve(const caliper_builder::blueprint::Blueprint& blueprint, std::string_view panel_id) override;
    caliper_builder::DataSources* frame_sources() override;
    uint64_t revision() const override;
    uint64_t generation(const caliper_builder::blueprint::Blueprint& blueprint, std::string_view panel_id) override;

private:
    caliper_builder::Session& session_;
    caliper_builder::ResolveLimits limits_;
};

inline SessionPanelSource::SessionPanelSource(caliper_builder::Session& session, caliper_builder::ResolveLimits limits)
    : session_(session), limits_(limits) {}

// What references and kept steps read now: the session's values, its kept
// steps and its cursor.
inline caliper_builder::ChainContext session_chain(caliper_builder::Session& session) {
    const caliper_builder::CursorState c = session.history().cursor();
    return caliper_builder::ChainContext{&session.values(), &session.history(), c.step, c.live};
}

inline PanelData SessionPanelSource::resolve(const blueprint::Blueprint& s, std::string_view panel_id) {
    const auto displayed = session_.displayed_open_blueprint();
    if (displayed && displayed->blueprint == s && displayed->blueprint.evaluation_owner == s.evaluation_owner)
        return session_.resolve_displayed(panel_id);
    const auto open = session_.open_blueprint();
    if (open && open->blueprint == s && open->blueprint.evaluation_owner == s.evaluation_owner)
        return session_.resolve(panel_id);
    const caliper_builder::ChainContext chain = session_chain(session_);
    return caliper_builder::resolve_panel(s, panel_id, session_.store(), limits_, &session_.data_sources(), &chain);
}

inline caliper_builder::DataSources* SessionPanelSource::frame_sources() { return &session_.data_sources(); }

inline uint64_t SessionPanelSource::revision() const { return session_.catalog().revision(); }

inline uint64_t SessionPanelSource::generation(const blueprint::Blueprint& s, std::string_view panel_id) {
    const caliper_builder::ChainContext chain = session_chain(session_);
    return caliper_builder::panel_generation(s, panel_id, session_.data_sources(), &chain);
}

}  // namespace caliper_host
