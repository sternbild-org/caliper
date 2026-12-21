// Linux procfs counters. A failed read or a counter reset starts a new
// interval. Never substitute a zero sample for missing data.
#pragma once
#include <cstdint>
#include <istream>
#include <optional>

namespace caliper_host::procfs {
struct Ticks { uint64_t busy, idle; };
std::optional<Ticks> cpu(std::istream& input);
std::optional<float> utilization(Ticks before, Ticks after);
std::optional<float> memory(std::istream& input);
}  // namespace caliper_host::procfs
