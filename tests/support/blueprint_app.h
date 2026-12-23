#pragma once
// A hidden app owns its script until quit. The test thread reads complete
// diagnostic lines and can act at a checkpoint. A second reader drains stdout
// separately because the browser tests check which stream received a value.
// A stopped script leaves the app open. End it on a stop or an early test exit.
#include "test_proc.h"

#include "core/platform/subprocess.h"

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace caliper_test {

class BlueprintApp {
public:
    explicit BlueprintApp(const caliper_builder::acp::SpawnOptions& options) {
        child_ = caliper_builder::acp::Process::spawn(options, &run_.error);
        if (!child_) return;
        child_->close_stdin();
        output_ = std::thread([this] {
            char bytes[BUFSIZ];
            std::size_t size;
            while (child_->read_stdout(bytes, sizeof bytes, &size, -1) == caliper_builder::acp::IoStatus::ok)
                run_.out.append(bytes, size);
        });
    }

    ~BlueprintApp() {
        if (!output_.joinable()) return;
        end_process(*child_);
        output_.join();
    }

    // Each line can satisfy only one wait, even when two actions report the same event.
    bool until(std::string_view prefix) {
        if (!child_ || stopped_) return false;
        for (;;) {
            const auto end = run_.err.find('\n', cursor_);
            if (end != std::string::npos) {
                const std::string_view line(run_.err.data() + cursor_, end - cursor_);
                cursor_ = end + 1;
                if (line.rfind("[ui] stopped:", 0) == 0) {
                    stopped_ = true;
                    return false;
                }
                if (!prefix.empty() && line.rfind(prefix, 0) == 0) return true;
                continue;
            }
            char bytes[BUFSIZ];
            std::size_t size;
            const auto status = child_->read_stderr(bytes, sizeof bytes, &size, -1);
            if (status == caliper_builder::acp::IoStatus::eof) return false;
            if (status != caliper_builder::acp::IoStatus::ok) {
                stopped_ = true;
                return false;
            }
            run_.err.append(bytes, size);
        }
    }

    caliper_builder::acp::RunResult finish() {
        if (child_) {
            until({});
            if (stopped_) run_.status = end_process(*child_);
            else child_->wait_for(-1, &run_.status);
            output_.join();
        }
        return std::move(run_);
    }

private:
    std::unique_ptr<caliper_builder::acp::Process> child_;
    std::thread output_;
    caliper_builder::acp::RunResult run_;
    std::size_t cursor_ = 0;
    bool stopped_ = false;
};

}  // namespace caliper_test
