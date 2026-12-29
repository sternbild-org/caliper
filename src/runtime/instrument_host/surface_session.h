// A surface session draws a remote instrument and tracks its process.
// The loader owns a surface session for the lifetime of each remote instrument.
// The frame thread drives it. The session reports faults through the entry.
#pragma once

#include <caliper/abi.h>
#include <functional>
#include <memory>
#include <string>

namespace caliper_host {
struct InstrumentEntry;
class InstrumentLoader;
class HostRenderer;
}

namespace caliper_surface {

// Both local and remote instruments publish status through the loader entry.
class Session {
public:
    virtual ~Session() = default;
    virtual void poll(caliper_host::InstrumentEntry& entry) = 0;
    virtual void draw(caliper_host::InstrumentEntry& entry, const CaliperFrameInfo& frame) = 0;
    virtual bool reaped() = 0;
    void close_page() {
        if (!close_requested_) half_close();
        close_requested_ = true;
    }
    bool stop(caliper_host::InstrumentEntry& entry);
    virtual bool waiting() const = 0;
    virtual bool captures_escape() const = 0;

private:
    virtual void half_close() = 0;
    virtual bool running() = 0;
    virtual void kill_child() = 0;
    bool close_requested_ = false;
};
using Factory = std::function<std::unique_ptr<Session>(caliper_host::InstrumentEntry&)>;

using StopCommand = std::function<void(const std::string&)>;

// The app links the provider for its renderer. A host without a shared
// surface leaves the loader on its in-process path.
void configure(caliper_host::InstrumentLoader&, caliper_host::HostRenderer&,
               std::function<bool()> overlay_open, StopCommand stop_command);

} // namespace caliper_surface
