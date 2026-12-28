// caliper_lock_holder: a second process that holds one file lock of Caliper for a test.
//   workspace <folder>    the lock of the workspace files
//   permissions <file>    the lock of the permissions file
//   stamp <folder>        the lock of the data schema stamp
// It prints "held" when it has the lock. The system releases the lock when the test ends this process.
#include <core/commands/permissions.h>
#include <core/workspace/workspace_files.h>
#include <runtime/instrument_host/platform/loader.h>

#include <future>
#include <iostream>
#include <string>
#include <system_error>

static int hold() {
    std::cout << "held" << std::endl;
    std::promise<void>().get_future().wait();
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 3) return 64;
    const std::string lock = argv[1];
    if (lock == "workspace") {
        std::error_code error;
        const caliper_workspace::WorkspaceLock held(argv[2], error);
        return error ? 1 : hold();
    }
    if (lock == "permissions") {
        const caliper_builder::AgentPermissionsLock held(argv[2]);
        return held.error() ? 1 : hold();
    }
    if (lock == "stamp") {
        const caliper_host::StampLock held(argv[2], caliper_host::StampLock::Mode::Exclusive);
        return held.locked() ? hold() : 1;
    }
    return 64;
}
