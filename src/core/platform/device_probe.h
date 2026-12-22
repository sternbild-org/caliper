// The host queries device zero once. A missing device or driver returns
// the CPU defaults. No device context or other resource escapes the probe.
#pragma once
#include "core/platform/device_query.h"
namespace caliper_host {
DeviceInfo detect_device();
}
