#include "core/platform/crash_guard.h"
#include "core/platform/fault_text.h"
#include <cstring>
#include <exception>

#include <algorithm>
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace caliper_host {
namespace {

thread_local sigjmp_buf t_jmp;
thread_local volatile sig_atomic_t t_active = 0;
thread_local volatile int t_signal = 0;

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL};
constexpr int kNumSignals = 4;
// SIGINFO: the three-argument handler. NODEFER is load-bearing: it keeps the
// signal unmasked in the handler, so the raise of a sent signal below delivers
// synchronously to the previous disposition. ONSTACK runs the handler on the
// thread's alternate stack — the only stack left after an overflow.
constexpr int kFlags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;

// Chain targets for faults we don't own, per kSignals entry: what was there
// when the guard installed itself (base), or — while a call has had to
// re-arm over a later installer — that installer (see Rearm).
struct sigaction g_base_previous[kNumSignals];
struct sigaction g_previous[kNumSignals];

const char* describe(int sig) {
    switch (sig) {
        case SIGSEGV: return kSignalTexts[0];
        case SIGBUS:  return kSignalTexts[1];
        case SIGFPE:  return kSignalTexts[2];
        case SIGILL:  return kSignalTexts[3];
        default:      return kSignalTexts[4];
    }
}

// A signal that a process sent does not occur again after the handler returns.
bool was_sent(int sig, const siginfo_t* info) {
#ifdef __APPLE__
    // macOS gives a sent signal the code of a fault. A memory fault has an address,
    // and a null address stays null when the handler raises the signal.
    return (sig != SIGSEGV && sig != SIGBUS) || !info->si_addr;
#else
    (void)sig;
    return info->si_code <= 0;
#endif
}

void fault_handler(int sig, siginfo_t* info, void*) {
    if (t_active) {
        t_signal = sig;
        siglongjmp(t_jmp, 1);
    }
    // Fault outside a guarded region, or on a thread that never guards: not
    // ours to contain. Put the previous disposition back and return, so the
    // fault occurs again and lands there exactly as if the guard had never been
    // installed — the default action (terminate), or an embedder's own crash
    // reporter, which needs the address of the fault. A fault can't
    // meaningfully be ignored, so SIG_IGN is treated as default.
    for (int i = 0; i < kNumSignals; i++) {
        if (kSignals[i] != sig) continue;
        const struct sigaction& prev = g_previous[i];
        const bool ignored = !(prev.sa_flags & SA_SIGINFO) &&
                             prev.sa_handler == SIG_IGN;
        if (ignored) std::signal(sig, SIG_DFL);
        else         sigaction(sig, &prev, nullptr);
        break;
    }
    if (was_sent(sig, info)) std::raise(sig);
}

bool is_ours(const struct sigaction& sa) {
    return (sa.sa_flags & SA_SIGINFO) && sa.sa_sigaction == fault_handler;
}

struct sigaction ours() {
    struct sigaction sa {};
    sa.sa_sigaction = fault_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = kFlags;
    return sa;
}

// Installed ONCE for the process (first guarded_call), not swapped per call:
// four sigactions in and four out per instrument entry point was eight syscalls
// a frame, and the saved-and-restored dance is what the chaining above
// replaces.
void install_handlers() {
    const struct sigaction sa = ours();
    for (int i = 0; i < kNumSignals; i++) {
        sigaction(kSignals[i], &sa, &g_base_previous[i]);
        g_previous[i] = g_base_previous[i];
    }
}

// A library that installs its own handler AFTER ours would silently switch
// the guard off: a test harness arms one around every case, Python's
// faulthandler around the interpreter. So each call checks (four reads, no
// writes in the common case) and, only if displaced, re-arms — the old
// per-call swap, now the fallback instead of the rule — chaining to the
// displacer meanwhile and restoring it once no guarded call needs ours.
//
// Dispositions are process-wide while guarded calls run on several threads
// at once (the frame thread and instrument job workers), so the re-arm is shared:
// whoever finds the guard displaced swaps it back in, and only the LAST
// guarded call out restores the displacer. A per-call restore would pull the
// guard out from under a call still running on another thread. The mutex is
// held only inside these two functions, never across fn, so a siglongjmp out
// of fn cannot strand it.
std::mutex g_rearm_mu;
int  g_rearm_depth = 0;                    // guarded calls in flight
struct sigaction g_rearm_saved[kNumSignals];
bool g_rearm_swapped[kNumSignals] = {};
bool g_rearm_warned = false;

struct Rearm {
    Rearm() {
        std::lock_guard<std::mutex> lk(g_rearm_mu);
        ++g_rearm_depth;
        const struct sigaction sa = ours();
        for (int i = 0; i < kNumSignals; i++) {
            struct sigaction cur {};
            if (sigaction(kSignals[i], nullptr, &cur) != 0 || is_ours(cur))
                continue;
            // Displaced (again, possibly mid-flight): the newest displacer is
            // the one to put back when the last guarded call leaves.
            sigaction(kSignals[i], &sa, &g_rearm_saved[i]);
            g_previous[i] = g_rearm_saved[i];
            g_rearm_swapped[i] = true;
            if (!g_rearm_warned) {
                g_rearm_warned = true;
                std::fprintf(stderr,
                             "[guard] another library replaced the %s handler; "
                             "re-arming the guard around each instrument call\n",
                             describe(kSignals[i]));
            }
        }
    }
    ~Rearm() {
        std::lock_guard<std::mutex> lk(g_rearm_mu);
        if (--g_rearm_depth > 0) return;
        for (int i = 0; i < kNumSignals; i++) {
            if (!g_rearm_swapped[i]) continue;
            sigaction(kSignals[i], &g_rearm_saved[i], nullptr);
            g_previous[i] = g_base_previous[i];
            g_rearm_swapped[i] = false;
        }
    }
};

// Per-thread alternate signal stack. A stack overflow faults on the guard
// page with no stack left for the handler itself; the handler runs here
// instead and siglongjmps back onto the (now unwound) normal stack. Set up
// lazily by the first guarded_call on each thread, released with the thread.
// Re-registered if something disabled it in between (the same scoped
// installers that swap handlers also swap alt stacks).
struct AltStack {
    void*  mem = nullptr;
    size_t size = 0;
    AltStack() {
        // More space for the signal handler costs memory on each guarded thread.
        constexpr size_t kMinAltStackBytes = 64 * 1024;
        size = std::max(static_cast<size_t>(SIGSTKSZ), kMinAltStackBytes);
        mem = std::malloc(size);
    }
    ~AltStack() {
        if (!mem) return;
        stack_t cur {};
        if (sigaltstack(nullptr, &cur) == 0 && cur.ss_sp == mem) {
            stack_t off {};
            off.ss_flags = SS_DISABLE;
            sigaltstack(&off, nullptr);
        }
        std::free(mem);
    }
    void ensure() {
        if (!mem) return;
        stack_t cur {};
        if (sigaltstack(nullptr, &cur) == 0 && !(cur.ss_flags & SS_DISABLE))
            return;                        // some alt stack is in place: fine
        stack_t ss {};
        ss.ss_sp = mem;
        ss.ss_size = size;
        ss.ss_flags = 0;
        sigaltstack(&ss, nullptr);
    }
};
thread_local AltStack t_altstack;

} // namespace

GuardResult guarded_call(const std::function<void()>& fn) {
    static std::once_flag once;
    std::call_once(once, install_handlers);
    t_altstack.ensure();
    Rearm rearm;

    GuardResult r;
    t_active = 1;
    if (sigsetjmp(t_jmp, 1) == 0) {
        // A C++ exception out of an instrument entry point is contained the
        // same way a signal is: the instrument quarantines, the host keeps its
        // frame.
        try {
            fn();
        } catch (const std::exception& e) {
            r.ok = false;
            r.fault = std::string("C++ exception: ") + e.what();
            r.kind = FaultKind::Exception;
        } catch (...) {
            r.ok = false;
            r.fault = "C++ exception (non-std type)";
            r.kind = FaultKind::Exception;
        }
    } else {
        r.ok = false;
        r.fault = describe(t_signal);
        r.kind = FaultKind::Signal;
    }
    t_active = 0;
    return r;
}

} // namespace caliper_host
