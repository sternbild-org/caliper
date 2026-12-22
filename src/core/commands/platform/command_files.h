#pragma once

#include "core/commands/permissions.h"
#include <cstdio>
#include <filesystem>

namespace caliper_builder::command_files {

// The caller closes the binary stream. A failed open returns null.
std::FILE* open_file(const std::filesystem::path& path, const char* mode);

enum class Access { allowed, unreadable, writable_by_others, wrong_owner };
long current_owner();
Access check_access(const std::filesystem::path& path, long owner);

// A stamp from the open stream identifies the new file even if another
// writer replaces it immediately after publication.
void capture_stamp(std::FILE* file, AgentPermissionsStamp& stamp);
AgentPermissionsStamp published_stamp(const std::string& path, const AgentPermissionsStamp& stamp);

}
