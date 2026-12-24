// Request a hardware flush because a checkpoint must survive loss of power.
#include <fcntl.h>

namespace caliper_builder::session_detail {
int flush_checkpoint(int fd) { return ::fcntl(fd, F_FULLFSYNC); }
}
