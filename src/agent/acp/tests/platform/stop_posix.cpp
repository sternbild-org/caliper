// Makes a child ignore SIGTERM for tests of forced termination.
#include <csignal>

// A frozen child must outlive the soft stop to exercise forced termination.
void ignore_soft_stop() { std::signal(SIGTERM, SIG_IGN); }
