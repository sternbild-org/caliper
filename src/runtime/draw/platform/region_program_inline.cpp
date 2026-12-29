// Uses the main region pass to set selection bits without a separate shader.
#include "runtime/draw/platform/region_program.h"

namespace caliper_draw {
// These hosts set the selection bits in the composed region pass.
const caliper_gfx::ProgramDesc* region_program(const caliper_gfx::Backend&) { return nullptr; }
}
