// The host, the viewer and Caliper Py name the severity levels of caliper.log.v1 from this table.
#pragma once

#include <caliper/services/log_v1.h>

#include <cstdint>

namespace caliper_host {

constexpr CaliperLogLevel log_level(uint32_t value) {
    return value <= CALIPER_LOG_ERROR ? static_cast<CaliperLogLevel>(value) : CALIPER_LOG_INFO;
}

struct LogLabel {
    const char* name;
    const char* column;  // Keep the message column aligned in the timestamped host log.
};

inline constexpr LogLabel kLogLabels[] = {
    {"debug", "DEBUG"}, {"info", "INFO "}, {"warn", "WARN "}, {"error", "ERROR"},
};

constexpr const LogLabel& log_label(uint32_t value) {
    return kLogLabels[log_level(value)];
}

}  // namespace caliper_host
