// The loader owns a surface session for the lifetime of each remote instrument.
// The frame thread drives it. The session reports faults through the entry.
#pragma once

#include <caliper/abi.h>
#include <functional>
#include <memory>

namespace caliper_host {
struct InstrumentEntry;
}

namespace caliper_surface {

// Both local and remote instruments publish status through the loader entry.
class Session {
public:
    virtual ~Session() = default;
    virtual void poll(caliper_host::InstrumentEntry& entry) = 0;
    virtual void draw(caliper_host::InstrumentEntry& entry, const CaliperFrameInfo& frame) = 0;
    virtual bool reaped() = 0;
    virtual void close_page() = 0;
    virtual bool stop(caliper_host::InstrumentEntry& entry) = 0;
    virtual bool waiting() const = 0;
    virtual bool captures_escape() const = 0;
};
using Factory = std::function<std::unique_ptr<Session>(caliper_host::InstrumentEntry&)>;

} // namespace caliper_surface
