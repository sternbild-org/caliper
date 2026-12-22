// The whole-file helper on Windows. The rename follows the Rust standard library,
// std::fs::rename on Windows (library/std/src/sys/fs/windows.rs): MoveFileExW
// with MOVEFILE_REPLACE_EXISTING first, and when that call is refused with
// ERROR_ACCESS_DENIED, a rename of the new file with POSIX semantics through
// SetFileInformationByHandle and FileRenameInfoEx.
//
// A reader that holds the old file open is the usual cause of the refusal.
// FILE_RENAME_FLAG_POSIX_SEMANTICS replaces a file that has open handles, and
// these handles keep the old content (FILE_RENAME_INFORMATION, Windows 10 version
// 1607 and later). A reader that opened the old file without FILE_SHARE_DELETE
// still blocks the replacement. Then the write returns the error, the old file
// stays whole, and the new file is removed. The helper does not try again,
// because no wait can know when that reader closes the file.
#include "protocol/platform/whole_file.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <random>
#include <string>

#include <fcntl.h>
#include <io.h>
#include <windows.h>

namespace caliper {
namespace fs = std::filesystem;

namespace {

std::error_code last_error(DWORD code = GetLastError()) { return {static_cast<int>(code), std::system_category()}; }

std::wstring new_file_name(const std::wstring& target_name) {
    std::random_device source;
    const std::uint64_t value = (std::uint64_t{source()} << 32) | source();
    wchar_t digits[17];
    std::swprintf(digits, 17, L"%016llx", static_cast<unsigned long long>(value));
    return L"." + target_name + L"." + digits + L".tmp";
}

// FILE_RENAME_INFO with its Flags member, which the SDK declares only for builds
// that target Windows 10 version 1607. The values are those of winbase.h.
struct RenameInfo {
    DWORD flags;
    HANDLE root;
    DWORD name_bytes;
    WCHAR name[1];
};
static_assert(offsetof(RenameInfo, name) == offsetof(FILE_RENAME_INFO, FileName), "FILE_RENAME_INFO layout");
constexpr DWORD kReplaceIfExists = 0x1;   // FILE_RENAME_FLAG_REPLACE_IF_EXISTS
constexpr DWORD kPosixSemantics = 0x2;    // FILE_RENAME_FLAG_POSIX_SEMANTICS
constexpr auto kFileRenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);

// The second step of the Rust method: open the new file with DELETE access and
// rename that handle over the target.
DWORD replace_with_posix_semantics(const fs::path& temp, const fs::path& target) {
    HANDLE file = CreateFileW(temp.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    const std::wstring name = fs::absolute(target).wstring();
    const std::size_t name_bytes = name.size() * sizeof(wchar_t);
    const std::size_t size = offsetof(RenameInfo, name) + name_bytes + sizeof(wchar_t);
    std::unique_ptr<unsigned char[]> buffer(new unsigned char[size]());
    auto* info = reinterpret_cast<RenameInfo*>(buffer.get());
    info->flags = kReplaceIfExists | kPosixSemantics;
    info->root = nullptr;
    info->name_bytes = static_cast<DWORD>(name_bytes);
    std::memcpy(info->name, name.data(), name_bytes);
    const BOOL renamed = SetFileInformationByHandle(file, kFileRenameInfoEx, info, static_cast<DWORD>(size));
    const DWORD error = renamed ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    return error;
}

}  // namespace

std::error_code write_whole_file(const fs::path& target, const FileFill& fill, FileDurability durability,
                                 FileAccess) {
    if (!target.has_filename()) return std::make_error_code(std::errc::invalid_argument);
    const fs::path temp = target.parent_path() / new_file_name(target.filename().wstring());
    // CREATE_NEW refuses a name that exists, as O_EXCL does on POSIX. No other
    // process needs the new file before the rename, thus it shares nothing.
    HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return last_error();

    std::error_code error;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_WRONLY);
    std::FILE* out = fd < 0 ? nullptr : _fdopen(fd, "wb");
    if (!out) {
        error = std::make_error_code(std::errc::io_error);
        if (fd >= 0) _close(fd);
        else CloseHandle(handle);
    } else {
        bool ok = fill(out) && std::fflush(out) == 0;
        if (!ok) error = std::make_error_code(std::errc::io_error);
        // FlushFileBuffers makes the drive write the content of the new file.
        if (ok && durability == FileDurability::disk && !FlushFileBuffers(handle)) {
            ok = false;
            error = last_error();
        }
        if (std::fclose(out) != 0 && ok) error = std::make_error_code(std::errc::io_error);
    }
    if (!error) {
        // MOVEFILE_WRITE_THROUGH returns after the rename is on the disk, which is
        // the Windows form of the folder sync on POSIX.
        const DWORD flags = MOVEFILE_REPLACE_EXISTING | (durability == FileDurability::disk ? MOVEFILE_WRITE_THROUGH : 0);
        if (!MoveFileExW(temp.c_str(), target.c_str(), flags)) {
            DWORD code = GetLastError();
            // As Rust, a refusal of the second step reports the first refusal.
            if (code == ERROR_ACCESS_DENIED && replace_with_posix_semantics(temp, target) == ERROR_SUCCESS)
                code = ERROR_SUCCESS;
            if (code != ERROR_SUCCESS) error = last_error(code);
        }
    }
    if (error) DeleteFileW(temp.c_str());
    return error;
}

std::error_code write_whole_file(const fs::path& target, std::string_view bytes, FileDurability durability,
                                 FileAccess access) {
    return write_whole_file(
        target, [&](std::FILE* out) { return std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size(); },
        durability, access);
}

}  // namespace caliper
