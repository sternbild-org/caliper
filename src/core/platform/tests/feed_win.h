#pragma once
#include "core/platform/feed_provider_win.h"
namespace {
// The channel ids the guaranteed tier must always vend on Windows. Battery and
// the NVML GPU channels are box-dependent (probe tier), so they are not here.
const char* const kGuaranteed[] = {"sys.cpu.util", "sys.mem.used"};
// GetSystemTimes is unconditional on Windows — always ticks.
const char* const kAlwaysTicks = "sys.cpu.util";
}
