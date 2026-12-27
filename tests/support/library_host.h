#pragma once
// A session host with one library instrument, for the tests of its launch: what
// the approval policy asks (started_library()) and how often the library started.
#include <core/session/session.h>

#include <optional>
#include <string>
#include <utility>

namespace caliper_test {

class LibraryHost final : public caliper_builder::SessionHost {
public:
    static constexpr const char* kId = "com.example.viewer";

    explicit LibraryHost(std::string library) : library_(std::move(library)) {}

    // Read and set these on the thread that drains the session.
    int starts = 0;
    bool open = false;   // the page shows the instrument

    std::optional<std::string> started_library(const std::string& id) override {
        return id == kId && !open ? std::optional<std::string>(library_) : std::nullopt;
    }
    caliper_builder::CommandOutput app_launch(const std::string& id) override {
        if (id != kId)
            return caliper_builder::CommandOutput::fail({"app.instrument_not_found", "No such instrument.", "args.id"});
        const bool already = std::exchange(open, true);
        if (!already) ++starts;
        return caliper_builder::CommandOutput::ok(
            {{"already_open", already}, {"id", id}, {"status", "ACTIVE"}, {"version", "1.0.0"}});
    }
    caliper_builder::CommandOutput app_info() override { return absent(); }
    caliper_builder::CommandOutput app_instruments() override { return absent(); }
    caliper_builder::CommandOutput capture_frame() override { return absent(); }
    caliper_builder::CommandOutput render_panel(const caliper_builder::blueprint::Blueprint&,
                                                const caliper_builder::PanelData&, int, int) override {
        return absent();
    }

private:
    static caliper_builder::CommandOutput absent() {
        return caliper_builder::CommandOutput::fail({"command.not_available", "This host only launches."});
    }
    std::string library_;
};

}  // namespace caliper_test
