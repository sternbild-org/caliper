#pragma once

#include "test_proc.h"

#ifndef _WIN32
namespace caliper_test {

// A failed script leaves the app open. End that child on the stop record.
// An exit test sends SIGTERM on the done record, as on logout. Other
// scripts end with quit and the app owns its exit.
inline int script_exit(Proc& app, bool terminate_on_done = false) {
    while (!app.eof && !app.exited()) {
        if (app.text.find("[ui] stopped") != std::string::npos ||
            (terminate_on_done && app.text.find("[ui] done") != std::string::npos)) {
            app.stop();
            break;
        }
        app.read_some(-1);   // The next output or the end of the pipe wakes the reader.
    }
    return app.wait();
}

}  // namespace caliper_test
#endif
