// The adapter borrows the descriptor through mmap. Return zero on success
// or the error number from the operation that prevents use of the mapping.
#pragma once
#include <sys/stat.h>
namespace caliper::device::host {
int allocate_backing(int fd, off_t bytes);
int check_live_backing(int fd, off_t bytes, const struct stat& status);
}
