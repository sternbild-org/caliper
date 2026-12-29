// The workspace closes file and directory handles when their owners release them.
#pragma once

#include <unistd.h>
#include <vector>

namespace caliper_workspace::files {
struct FileHandle {
    int value = -1;
    ~FileHandle() { if (value >= 0) ::close(value); }
};
struct DirectoryHandle { FileHandle dir; };
struct TempFile : FileHandle {};
int rename_exclusive(int source, const char* from, int target, const char* to);
bool exclusive_rename_unsupported(int error);
}  // namespace caliper_workspace::files
