#pragma once

#include <windows.h>
#include <filesystem>
#include <vector>

namespace caliper_workspace::files {
struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
// Anchor operations to a directory handle. On Windows, open each ancestor
// without FILE_SHARE_DELETE to keep the path stable until all handles close.
struct DirectoryHandle {
    std::filesystem::path path;
    std::vector<HANDLE> ancestors;
    ~DirectoryHandle() { for (auto h : ancestors) CloseHandle(h); }
};
struct TempFile : FileHandle { DWORD attributes = INVALID_FILE_ATTRIBUTES; };
}  // namespace caliper_workspace::files
