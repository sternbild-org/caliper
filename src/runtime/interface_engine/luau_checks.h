// The runtime owns the immutable checks for the life of the host.
// A caller on any thread can use the same provider.
#pragma once

#include "core/blueprint/luau_checks.h"

namespace caliper_ui {

const caliper_builder::LuauChecks& luau_checks();

}  // namespace caliper_ui
