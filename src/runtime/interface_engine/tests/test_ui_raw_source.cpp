// A tensor view can start between aligned words.
#include "runtime/interface_engine/ui_raw_source.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>

TEST_CASE("a raw tensor read preserves an unaligned half precision value") {
    const std::uint16_t half = 0xbe00;  // IEEE 754 binary16 encodes -1.5 with this bit pattern.
    alignas(std::uint16_t) std::uint8_t bytes[1 + sizeof(half)]{};
    std::memcpy(bytes + 1, &half, sizeof(half));
    CHECK(caliper_ui::ui_raw_read_scalar(bytes + 1, caliper_ui::UiRawDType::f16) == -1.5);
}
