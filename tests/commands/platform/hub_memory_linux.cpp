#include <cstddef>

// The hub stress test measures a Mach task on macOS. Zero tells the test
// that the host does not supply this measurement.
size_t rss_bytes() { return 0; }
