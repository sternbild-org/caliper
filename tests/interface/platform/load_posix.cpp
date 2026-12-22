#include "system_load.h"
#include <cstdlib>
#include <unistd.h>

double caliper_test::system_load() {
    // The reports use only the one-minute average, the first getloadavg value.
    double load = 0;
    return getloadavg(&load, 1) == 1 ? load : 0;
}
