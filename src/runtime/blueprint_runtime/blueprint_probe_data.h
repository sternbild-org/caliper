// A data probe makes a panel fixture without a write to the live source.
// The probe takes panel data by value and runs on the caller's thread.
// The caller receives the modified data with new storage for each replacement tensor.
#pragma once

#include "core/session/resolve.h"

#include <string_view>

namespace caliper_host {

caliper_builder::PanelData probe_data(caliper_builder::PanelData data, std::string_view fixture);

}  // namespace caliper_host
