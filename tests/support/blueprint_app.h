#pragma once
// A hidden app owns its script until quit. The test thread reads complete
// diagnostic lines and can act at a checkpoint. A second reader drains stdout
// separately because the browser tests check which stream received a value.
// A stopped script leaves the app open. End it on a stop or an early test exit.
#include "gpu_skip.h"
#include "platform/test_proc_posix.h"

#include "core/platform/subprocess.h"
#include "runtime/embed/core_lifecycle.h"

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace caliper_test {

// The app and test link the same core. Ask it which backend the child must
// report. Selection alone cannot show that the child started the renderer.
inline bool app_renderer_ready(const std::string& log, int code) {
    std::string why;
    const auto renderer = caliper_host::core_select_renderer(&why);
    REQUIRE_MESSAGE(renderer, why);
    const std::string backend = renderer->name();
    const auto start = caliper_test::app_renderer_start(log, code, backend);
    if (start == caliper_test::AppRendererStart::no_device) {
        CALIPER_NOTE_NO_GPU("no device for " << backend);
        return false;
    }
    REQUIRE_MESSAGE(start == caliper_test::AppRendererStart::started, "expected [renderer] " << backend);
    return true;
}

class BlueprintApp {
    // A diagnostic signal can interrupt either unbounded read. The process
    // API reports that interruption as a timeout, and the pipe stays open.
    using IoStatus = caliper_builder::acp::IoStatus;

public:
    explicit BlueprintApp(const caliper_builder::acp::SpawnOptions& options) {
        child_ = caliper_builder::acp::Process::spawn(options, &run_.error);
        if (!child_) return;
        child_->close_stdin();
        output_ = std::thread([this] {
            char bytes[BUFSIZ];
            std::size_t size;
            for (;;) {
                const auto status = child_->read_stdout(bytes, sizeof bytes, &size, -1);
                if (status == IoStatus::timeout) continue;
                if (status != IoStatus::ok) break;
                run_.out.append(bytes, size);
            }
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
            if (status == IoStatus::timeout) continue;
            if (status == IoStatus::eof) return false;
            if (status == IoStatus::error) {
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
