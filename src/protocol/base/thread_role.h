// ThreadRole: the one thread that uses an object. An owner holds a role as a field, marks its other fields with
// CALIPER_GUARDED_BY(role) and calls `check` at the start of each public operation. A private function that needs the
// thread carries CALIPER_REQUIRES(role).
//
// A role is no lock: no thread waits for it, and it makes no object safe for two threads. An object that two threads use
// has a mutex or a queue. One role belongs to one owner. A type that lives only inside its owner is a guarded field of
// the owner and has no role.
//
// The first call of `check` binds the role to its thread, thus one thread can make the object and another one can use it.
// The binding never changes. Clang Thread Safety Analysis refuses at compile time a use of a guarded field with no check
// before it. At run time, a check on another thread throws std::logic_error with the code thread.not_owner. No
// destructor calls `check`, because an exception in a destructor ends the process.
#pragma once

#include "protocol/base/thread_safety.h"

#include <atomic>
#include <thread>

namespace caliper_host {

class CALIPER_CAPABILITY("thread role") ThreadRole {
public:
    ThreadRole() = default;
    ThreadRole(const ThreadRole&) = delete;
    ThreadRole& operator=(const ThreadRole&) = delete;

    void check() const CALIPER_ASSERT_CAPABILITY(this);

private:
    // A read of the owner also binds it. The value is atomic because the wrong thread reads it too.
    mutable std::atomic<std::thread::id> owner_{std::thread::id{}};
};

}  // namespace caliper_host
