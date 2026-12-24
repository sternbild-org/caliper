// Fill caller-owned bytes with the system random generator for a local
// discovery token. Each call owns its source. Generator errors propagate.
#pragma once

#include <cstddef>
#include <cstdint>

namespace caliper::platform {
void secure_random(std::uint8_t* bytes, std::size_t count);
}
