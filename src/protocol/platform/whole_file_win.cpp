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
#include "protocol/platform/whole_file_state.h"
#include <cerrno>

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


namespace {

// Transfer ownership to the CRT, including on each failure path.
std::FILE* stream_from(HANDLE handle, int flags, const char* mode) {
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | flags);
    if (fd < 0) {
        CloseHandle(handle);
        return nullptr;
    }
    auto* file = _fdopen(fd, mode);
    if (!file) _close(fd);
    return file;
}

}  // namespace

std::FILE* open_shared_reader(const fs::path& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        errno = code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
        return nullptr;
    }
    return stream_from(handle, _O_RDONLY, "rb");
}

WholeFile::State::~State() {
    if (out) std::fclose(out);
    if (!temp.empty()) DeleteFileW(temp.c_str());
}

std::error_code WholeFile::State::sync() {
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(out)));
    return FlushFileBuffers(handle) ? std::error_code{} : last_error();
}

std::error_code WholeFile::create(const fs::path& target, FileDurability durability, FileAccess) {
    if (!target.has_filename()) return std::make_error_code(std::errc::invalid_argument);
    auto s = std::make_unique<State>();
    s->target = target;
    s->durability = durability;
    auto temp = target.parent_path() / new_file_name(target.filename().wstring());
    HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return last_error();
    s->temp = std::move(temp);
    s->out = stream_from(handle, _O_WRONLY, "wb");
    if (!s->out) return std::make_error_code(std::errc::io_error);
    state_ = std::move(s);
    return {};
}

std::error_code WholeFile::commit(bool exclusive) {
    if (auto ec = finish()) return ec;
    auto& s = *state_;
    DWORD flags = exclusive ? 0 : MOVEFILE_REPLACE_EXISTING;
    if (s.durability == FileDurability::disk) flags |= MOVEFILE_WRITE_THROUGH;
    if (!MoveFileExW(s.temp.c_str(), s.target.c_str(), flags)) {
        const DWORD code = GetLastError();
        if (exclusive || code != ERROR_ACCESS_DENIED ||
            replace_with_posix_semantics(s.temp, s.target) != ERROR_SUCCESS) return last_error(code);
    }
    s.temp.clear();
    return {};
}

std::error_code publish_new_entry(const fs::path& stage, const fs::path& target) {
    if (!MoveFileExW(stage.c_str(), target.c_str(), 0)) return last_error();
    return {};
}

}  // namespace caliper
