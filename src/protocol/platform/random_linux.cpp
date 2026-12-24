#include "protocol/platform/random.h"

#include <fstream>
#include <random>

namespace caliper::platform {

void secure_random(std::uint8_t* bytes, std::size_t count) {
    std::ifstream source("/dev/urandom", std::ios::binary);
    source.read(reinterpret_cast<char*>(bytes), static_cast<std::streamsize>(count));
    if (!source) {
        // A restricted host can lack a device node. Replace any partial read.
        std::random_device random;
        for (std::size_t i = 0; i < count; ++i) bytes[i] = static_cast<std::uint8_t>(random());
    }
}

}
