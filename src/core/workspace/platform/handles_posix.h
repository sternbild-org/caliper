#pragma once

#include <unistd.h>
#include <vector>

namespace caliper_workspace::files {
struct FileHandle {
    int value = -1;
    ~FileHandle() { if (value >= 0) ::close(value); }
};
struct DirectoryHandle { FileHandle dir; };
}  // namespace caliper_workspace::files
