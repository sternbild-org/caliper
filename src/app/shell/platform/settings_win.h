#pragma once
#include "app/shell/desktop_settings.h"
#include <windows.h>

namespace caliper_host {
namespace fs = std::filesystem;
namespace settings {
inline bool publish(const fs::path& file, const fs::path& path) {
    // A concurrent writer owns an existing destination.
    return MoveFileExW(file.c_str(), path.c_str(), 0);
}
}


struct DesktopSettings::File {
    std::error_code error;
    HANDLE handle;
    explicit File(const fs::path& path, bool write = true)
        : handle(CreateFileW(path.c_str(), write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_DELETE | (write ? 0 : FILE_SHARE_WRITE),
                            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {
        if (handle == INVALID_HANDLE_VALUE) error = {static_cast<int>(GetLastError()), std::system_category()};
    }
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

    Revision revision() const {
        if (error) return {error};
        BY_HANDLE_FILE_INFORMATION info{};
        FILE_BASIC_INFO basic{};
        if (!GetFileInformationByHandle(handle, &info) ||
            !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
            return {{static_cast<int>(GetLastError()), std::system_category()}};
        if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            GetFileType(handle) != FILE_TYPE_DISK || info.nNumberOfLinks != 1)
            return {std::make_error_code(std::errc::invalid_argument)};
        return {{}, {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                     info.nFileSizeHigh, info.nFileSizeLow, uint64_t(basic.LastWriteTime.QuadPart),
                     uint64_t(basic.ChangeTime.QuadPart)}};
    }

    std::ptrdiff_t read(std::string& buffer) const {
        DWORD size;
        if (!ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &size, nullptr)) return -1;
        return size;
    }

    bool write(const std::string& text, std::size_t previous_size) const {
        DWORD size;
        return SetFilePointerEx(handle, LARGE_INTEGER{}, nullptr, FILE_BEGIN) &&
               WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &size, nullptr) &&
               size == text.size() && (text.size() >= previous_size || SetEndOfFile(handle));
    }
};

DesktopSettings::Revision DesktopSettings::inspect(const fs::path& path) {
    // Use identity and change time as well as size and modification time.
    return File(path, false).revision();
}
}  // namespace caliper_host
