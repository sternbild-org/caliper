#pragma once

#include "core/workspace/workspace_files.h"
#include "workspace_handles.h"

namespace caliper_workspace::files {

namespace fs = std::filesystem;

// A pinned parent keeps each operation relative to the checked directory.
// Handles close with their owner unless file_stream transfers ownership.
struct ParentDirectory : DirectoryHandle {
    std::error_code open(const fs::path& root, const fs::path& relative, bool create);
};

std::error_code last_error();
std::error_code pin(DirectoryHandle& directory, const fs::path& root, const fs::path& parent, bool create);
void lock_file(const ParentDirectory& parent, bool wait, FileHandle& file, std::error_code& ec,
               caliper_builder::JobControl* control);
std::error_code open_file(const ParentDirectory& parent, const fs::path& name, bool append,
                          FileHandle& file, std::uintmax_t& size);
std::error_code read_bytes(FileHandle& file, char* buffer, size_t capacity, size_t& count);
FILE* file_stream(FileHandle& file, const char* mode);

// Create a unique file, then publish it or remove it after a write error.
std::error_code begin_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                            FileAccess access, TempFile& file);
std::error_code finish_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                             FileAccess access, const TempFile& file, std::error_code ec);

std::error_code directory_names(const ParentDirectory& parent, std::vector<fs::path>& names);
std::error_code create_stage(const ParentDirectory& parent, const fs::path& name);
std::error_code move_exclusive(const ParentDirectory& source, const fs::path& a,
                               const ParentDirectory& dest, const fs::path& b);
std::error_code check_entry(const ParentDirectory& parent, const fs::path& name, bool directory);
std::error_code unlink_entry(const ParentDirectory& parent, const fs::path& name, bool directory);

}  // namespace caliper_workspace::files
