// Defines the system channels required by the Mac feed tests.
#pragma once
#include "core/platform/feed_provider.h"
namespace {
// The channel ids the guaranteed tier must always vend on a Mac.
const char* const kGuaranteed[] = {
    "sys.cpu.util", "sys.mem.used", "sys.thermal.state", "sys.gpu.util"};
// Never fails on a Mac (public ProcessInfo API) — always ticks.
const char* const kAlwaysTicks = "sys.thermal.state";
}
