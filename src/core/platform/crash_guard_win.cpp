#include "core/platform/crash_guard.h"
#include <cstring>
#include <exception>

#include <windows.h>
#include <malloc.h>   // _resetstkoflw
#include <cstdio>

namespace caliper_host {
namespace {
// A C++ throw is itself an SEH exception (0xE06D7363); caught in its own
// frame it is reported by name, and the instrument quarantines exactly as it
// would for a signal on POSIX. (SEH __try cannot share a function with C++
// try, hence the split.) Returns 0 ok, 1 threw.
int cxx_invoke(const std::function<void()>* fn, std::string* fault) {
    try {
        (*fn)();
        return 0;
    } catch (const std::exception& e) {
        *fault = std::string("C++ exception: ") + e.what();
        return 1;
    } catch (...) {
        *fault = "C++ exception (non-std type)";
        return 1;
    }
}

// SEH needs a frame without C++ objects requiring unwinding. Returns 0 ok,
// 1 C++ exception (fault set), 2 SEH fault (code set).
int seh_invoke(const std::function<void()>* fn, std::string* fault,
               unsigned long* code) {
    __try {
        return cxx_invoke(fn, fault);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *code = GetExceptionCode();
        return 2;
    }
}
} // namespace

GuardResult guarded_call(const std::function<void()>& fn) {
    GuardResult r;
    unsigned long code = 0;
    std::string fault;
    const int rc = seh_invoke(&fn, &fault, &code);
    // A stack overflow is raised by the thread's guard page, and raising it
    // spends that page. Until it is re-armed, the next overflow on this
    // thread meets no guard at all: no exception is raised and the process
    // dies outright. The stack is unwound by now, so re-arm it here.
    if (rc == 2 && code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    if (rc == 1) {
        r.ok = false;
        r.fault = fault;
        r.kind = FaultKind::Exception;
    } else if (rc == 2) {
        r.ok = false;
        char buf[64];
        snprintf(buf, sizeof buf, "SEH exception 0x%08lX", code);
        r.fault = buf;
        r.kind = FaultKind::Signal;
    }
    return r;
}
} // namespace caliper_host
