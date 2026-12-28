// The calls of a producer that differ between the hosts.
#pragma once

#include <cstdint>

#include <sys/types.h>

namespace caliper_live {

// A new object of shared memory that no name reaches, or -1 with errno.
int new_segment_file();

bool token_suffix(uint32_t& suffix);   // six random hexadecimal digits
const char* program_name();

// The PID namespace of this process. A raw clone skips the fork handlers and can give
// its child the same PID in another namespace, so a PID alone does not name the producer.
class ProcessNamespace {
public:
    bool read();            // false with errno
    bool current() const;   // true in the namespace that read() found

private:
    dev_t device_ = 0;
    ino_t inode_ = 0;
};

}  // namespace caliper_live
