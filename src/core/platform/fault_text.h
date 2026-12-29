// This table supplies the signal descriptions for the crash guard.
#pragma once
namespace caliper_host {
// The guard's own fault texts, shared by both platforms' guarded_call and
// read back by fault_kind_of(): describe() (POSIX) names a contained signal
// with one of these, the SEH path reports "SEH exception 0x%08lX", and both
// report a C++ throw as "C++ exception: <what()>" or "C++ exception (non-std
// type)".
inline constexpr const char* kSignalTexts[] = {
    "SIGSEGV (invalid memory access)",
    "SIGBUS (bad memory alignment/mapping)",
    "SIGFPE (arithmetic fault)",
    "SIGILL (illegal instruction)",
    "signal",
};
}
