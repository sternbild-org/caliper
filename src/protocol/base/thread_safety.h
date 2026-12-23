#pragma once
// Annotations for Clang Thread Safety Analysis (-Wthread-safety,
// https://clang.llvm.org/docs/ThreadSafetyAnalysis.html). They turn a comment such as
// "guarded by mu_" into a rule that the compiler checks. An access to an annotated member
// outside its mutex, or with no check of its thread role, is then a warning. The macros are
// empty for other compilers.
//
// The analysis follows std::mutex with std::lock_guard and std::scoped_lock of one mutex. It
// does not follow std::unique_lock, a condition variable's predicate, or a lambda that runs
// under its caller's lock. Give such a lambda CALIPER_REQUIRES(mutex). Give a function that
// waits with std::unique_lock CALIPER_NO_THREAD_SAFETY_ANALYSIS and a comment that names the
// mutex. The analysis does not check constructors, destructors, or a pointer to a guarded
// member after the unlock.
//
// A thread role (thread_role.h) is a capability with no lock. The analysis proves that each
// function that touches a guarded member calls the check of the role first or requires the
// role from its caller. It does not know which thread runs, thus it proves neither that the
// thread is the right one nor that the check ran on it. The check does that at run time.

#if defined(__clang__)
#define CALIPER_THREAD_ANNOTATION(x) __attribute__((x))
#else
#define CALIPER_THREAD_ANNOTATION(x)
#endif

// The class is a capability: a mutex or a role that a function holds. Messages call it `name`.
#define CALIPER_CAPABILITY(name) CALIPER_THREAD_ANNOTATION(capability(name))
// After a call of the function the caller holds `role`. The function throws when that is not true.
#define CALIPER_ASSERT_CAPABILITY(role) CALIPER_THREAD_ANNOTATION(assert_capability(role))
// The member is read and written only with `mutex` held. A thread role takes the same place.
#define CALIPER_GUARDED_BY(mutex) CALIPER_THREAD_ANNOTATION(guarded_by(mutex))
// The caller of the function holds `mutex` or the thread role.
#define CALIPER_REQUIRES(mutex) CALIPER_THREAD_ANNOTATION(requires_capability(mutex))
// The analysis skips the function body.
#define CALIPER_NO_THREAD_SAFETY_ANALYSIS CALIPER_THREAD_ANNOTATION(no_thread_safety_analysis)
