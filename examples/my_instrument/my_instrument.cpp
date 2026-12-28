// The host owns this instrument and calls it on the frame thread.
// Initialization needs only the log service. The macro catches exceptions.
// --8<-- [start:example]
#include <caliper/caliper.hpp>

class MyInstrument final : public caliper::Instrument {
public:
    bool on_init(caliper::Host& host) override {
        host.log_info("hi");
        return true;
    }
    void on_frame(const caliper::Frame&) override {}
    void on_cleanup() override {}
};

CALIPER_INSTRUMENT(MyInstrument,
    .id       = "ai.caliperapp.my-instrument",
    .version  = "0.1.0",
    .name     = "My Instrument",
    .summary  = "Log a greeting at initialization.",
    .tag      = "Demo",
    .services = {CALIPER_LOG_V1})
// --8<-- [end:example]
