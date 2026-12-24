// Commit the file and its metadata before the directory entry is published.
#include <unistd.h>

namespace caliper_builder::session_detail {
int flush_checkpoint(int fd) { return ::fsync(fd); }
}
