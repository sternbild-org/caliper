#include "app/builder/platform/entities.h"
#include "protocol/caliper_codes.gen.h"

namespace caliper_host {
namespace cb = caliper_builder;
cb::CommandOutput render_entities(std::unique_ptr<BlueprintOffscreen>&,
                                  const std::function<cb::Session*()>&,
                                  const cb::blueprint::Panel&, const cb::PanelData&, int, int) {
    return cb::CommandOutput::fail(cb::Error(caliper_codes::kPanelRenderFailed,
        "The scene of entities draws off screen only with the Metal renderer for now."));
}
}
