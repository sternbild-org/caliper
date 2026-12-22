#pragma once
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include <core/session/session.h>

namespace caliper_host {
// The canvas belongs to the page. Reuse its device for subsequent scene draws.
caliper_builder::CommandOutput render_entities(
    std::unique_ptr<BlueprintOffscreen>& canvas,
    const std::function<caliper_builder::Session*()>& session,
    const caliper_builder::blueprint::Panel& panel,
    const caliper_builder::PanelData& data, int width, int height);
}
