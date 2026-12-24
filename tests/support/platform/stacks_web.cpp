#include "stacks.h"

// The browser owns the thread stacks and the console.
void caliper_test::protect_report_pipe() {}
bool caliper_test::dump_thread_stacks() { return false; }
