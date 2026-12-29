// Selects a separate shader pass for region masks when the backend requires one.
#pragma once
#include "compute/gfx/gfx.h"

namespace caliper_draw {
// Return the built-in second pass when selection needs a separate mask
// update. A null result selects the single composed pass.
const caliper_gfx::ProgramDesc* region_program(const caliper_gfx::Backend& backend);
}
