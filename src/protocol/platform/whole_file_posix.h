// The folder form of the whole-file helper for POSIX systems. A caller that
// already holds an open folder, such as the pinned parent folder of a workspace
// file, publishes relative to that folder. Then a link that replaces a folder of
// the path between the check and the write cannot redirect the file.
#pragma once

#include "protocol/platform/whole_file.h"

namespace caliper {

// Atomic no-replace operation for both files and directories.
int rename_exclusive(int source, const char* from, int target, const char* to);

// The same as write_whole_file, with `name` relative to the open folder `folder`.
// The new file and the rename both stay in that folder.
std::error_code write_whole_file_at(int folder, const std::filesystem::path& name, const FileFill& fill,
                                    FileDurability durability, FileAccess access);

}  // namespace caliper
