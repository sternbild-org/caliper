// A standalone builder checks the piece files without a Luau compiler.
// The null callback is immutable and owns no state.
#include "compute/programs/pieces.h"

namespace caliper_builder::programs {
LuauSourceCheck* const check_luau_source = nullptr;
}  // namespace caliper_builder::programs
