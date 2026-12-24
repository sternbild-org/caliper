#include "app/platform/desktop.h"

namespace caliper_host {
// Startup rejects stream attachment before the app can read stdin.
int read_stream_link(std::string&) { return 0; }
}
