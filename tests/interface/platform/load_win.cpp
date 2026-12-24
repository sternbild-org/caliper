#include "system_load.h"

// The Windows report uses zero because the CRT has no getloadavg.
double caliper_test::system_load() { return 0; }
