#include "child.h"

// The signal and process group modes require POSIX.
int child_process_mode(const std::string&, int, char**) { return 64; }
