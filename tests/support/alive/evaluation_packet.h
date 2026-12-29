// The session and panel tests share the tensor format for evaluation replies.
#pragma once

#include "core/loaders/tensor.h"

#include <cstdint>
#include <initializer_list>

namespace alive_test {

caliper_builder::TensorData evaluation_packet(char id, std::int64_t step, bool single,
                                               std::initializer_list<const char*> roles);

}  // namespace alive_test
