#include "protocol/platform/random.h"

#include <stdlib.h>

namespace caliper::platform {

void secure_random(std::uint8_t* bytes, std::size_t count) {
    arc4random_buf(bytes, count);
}

}
