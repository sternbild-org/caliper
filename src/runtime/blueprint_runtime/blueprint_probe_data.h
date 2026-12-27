// A data probe makes a panel fixture without a write to the live source.
#pragma once

#include "core/session/resolve.h"

#include <string_view>

namespace caliper_host {

caliper_builder::PanelData probe_data(caliper_builder::PanelData data, std::string_view fixture);

}  // namespace caliper_host
