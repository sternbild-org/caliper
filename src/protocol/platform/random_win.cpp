#include "protocol/platform/random.h"
#include <random>

namespace caliper::platform {
void secure_random(std::uint8_t* bytes, std::size_t count) {
    std::random_device random;  // MSVC uses the system random generator.
    for (std::size_t i = 0; i < count; ++i) bytes[i] = static_cast<std::uint8_t>(random());
}
}
