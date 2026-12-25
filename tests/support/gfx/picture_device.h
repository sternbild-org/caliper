#pragma once

#include "compute/gfx/gfx.h"

namespace picture_test {

// The backend and its program table belong to the same device. The test
// releases its views and readbacks before the device closes.
using Draw = void(caliper_gfx::Backend&, const caliper_gfx::ProgramDesc*, const char* profile);
void with_device(Draw draw);

}  // namespace picture_test
