// macOS finds a live producer by its process ID, thus the file needs no other owner.
#include "support/stream_file.h"

namespace caliper_test {

bool own_stream_file(int, caliper_net::Json& record) {
    record.set("version", caliper_net::Json(1));
    return true;
}

}  // namespace caliper_test
