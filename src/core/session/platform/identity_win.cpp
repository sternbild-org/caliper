// Return the interpreter identity for review. The call owns its handle and returns
// an empty string when the interpreter cannot be inspected.
#include "core/session/runner_commands.h"
#include <filesystem>
#include <windows.h>

namespace caliper_builder {
namespace fs = std::filesystem;

std::string run_interpreter_identity(const std::string& path) {
    if (path.empty()) return {};
    HANDLE file = CreateFileW(fs::u8path(path).c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    const bool ok = GetFileInformationByHandle(file, &info) &&
                    GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic));
    CloseHandle(file);
    if (!ok) return {};
    return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(info.nFileIndexHigh) + ":" +
           std::to_string(info.nFileIndexLow) + ":" + std::to_string(info.dwFileAttributes) + ":" +
           std::to_string(info.nFileSizeHigh) + ":" + std::to_string(info.nFileSizeLow) + ":" +
           std::to_string(info.ftLastWriteTime.dwHighDateTime) + ":" + std::to_string(info.ftLastWriteTime.dwLowDateTime) +
           ":" + std::to_string(basic.ChangeTime.QuadPart);
}

}  // namespace caliper_builder
