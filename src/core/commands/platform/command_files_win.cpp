#include "core/commands/platform/command_files.h"
#include <cstring>
#include <fstream>

namespace caliper_builder {
namespace fs = std::filesystem;

namespace command_files {

std::FILE* open_file(const fs::path& p, const char* mode) {
    // The wide API preserves non-ASCII workspace paths.
    std::wstring wmode(mode, mode + std::strlen(mode));
    return _wfopen(p.c_str(), wmode.c_str());
}

// The file system enforces the Windows access control list when the file opens.
long current_owner() { return -1; }
Access check_access(const fs::path&, long) { return Access::allowed; }

std::string write_temp(const fs::path& tmp, const std::string& text, AgentPermissionsStamp&) {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << text;
    if (!f) return "the temporary file cannot be written";
    return {};
}

AgentPermissionsStamp published_stamp(const std::string& path, const AgentPermissionsStamp&) {
    return agent_permissions_stamp(path);
}

}  // namespace command_files

AgentPermissionsStamp agent_permissions_stamp(const std::string& path) {
    AgentPermissionsStamp out;
    std::error_code ec;
    const fs::path p = fs::u8path(path);
    out.exists = fs::exists(p, ec);
    if (out.exists) {
        out.size = static_cast<long long>(fs::file_size(p, ec));
        out.mtime_ns = static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count());
    }
    return out;
}

// Windows shares no flock file with the POSIX permission writer.
AgentPermissionsLock::AgentPermissionsLock(const std::string&) {}
AgentPermissionsLock::~AgentPermissionsLock() = default;

}  // namespace caliper_builder
