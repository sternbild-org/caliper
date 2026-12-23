#include "core/workspace/platform/files.h"
#include "core/jobs/job_control.h"
#include <fcntl.h>
#include <io.h>

namespace caliper_workspace::files {
std::error_code last_error() { return {static_cast<int>(GetLastError()), std::system_category()}; }

std::error_code pin(DirectoryHandle& directory, const fs::path& root, const fs::path& parent, bool create) {
    auto& path = directory.path;
    auto& ancestors = directory.ancestors;
    // Deny delete access to each ancestor until the operation ends.
    path = root;
    auto part = parent.begin();
    for (;;) {
        HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) return last_error();
        ancestors.push_back(h);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(h, &info)) return last_error();
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return std::make_error_code(std::errc::not_a_directory);
        if (part == parent.end()) break;
        path /= *part++;
        if (create && !CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return last_error();
    }
    return {};
}

void lock_file(const ParentDirectory& parent, bool wait, FileHandle& file, std::error_code& ec,
               caliper_builder::JobControl* control) {
    // One exclusive byte serializes writers. Refuse reparse points before the lock.
    HANDLE h = CreateFileW((parent.path / ".caliper-files.lock").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info{};
        OVERLAPPED region{};
        const bool regular = GetFileInformationByHandle(h, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        bool locked = regular && LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY),
                                            0, 1, 0, &region);
        DWORD error = GetLastError();
        if (regular && !locked && error == ERROR_IO_PENDING) {
            // Install after submission. A previous cancellation immediately
            // cancels this operation and the worker collects its completion.
            if (control) control->interrupt_with([&] { CancelIoEx(h, &region); });
            DWORD bytes = 0;
            locked = GetOverlappedResult(h, &region, &bytes, TRUE);
            error = GetLastError();
            if (control) control->interrupt_with({});
        }
        if (locked) {
            file.value = h;
            return;
        }
        CloseHandle(h);
        if (error == ERROR_OPERATION_ABORTED) {
            ec = std::make_error_code(std::errc::operation_canceled);
            return;
        }
        if (error == ERROR_LOCK_VIOLATION) {
            ec = std::make_error_code(std::errc::resource_unavailable_try_again);
            return;
        }
    }
    ec = std::make_error_code(std::errc::permission_denied);
}

std::error_code open_file(const ParentDirectory& parent, const fs::path& name, bool append,
                          FileHandle& file, std::uintmax_t& size) {
    const DWORD access = append ? FILE_APPEND_DATA | FILE_READ_ATTRIBUTES : GENERIC_READ;
    file.value = CreateFileW((parent.path / name).c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) return last_error();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.value, &info)) return last_error();
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        GetFileType(file.value) != FILE_TYPE_DISK) return std::make_error_code(std::errc::invalid_argument);
    // An alias could direct private output into an unrelated file.
    if (append && info.nNumberOfLinks != 1) return std::make_error_code(std::errc::invalid_argument);
    size = (static_cast<std::uintmax_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    return {};
}
// On success the stream owns the descriptor.
FILE* file_stream(FileHandle& file, const char* mode) {
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(file.value), _O_BINARY | (*mode == 'r' ? _O_RDONLY : _O_WRONLY));
    if (fd < 0) return nullptr;
    file.value = INVALID_HANDLE_VALUE;
    FILE* stream = _fdopen(fd, mode);
    if (!stream) _close(fd);
    return stream;
}

std::error_code read_bytes(FileHandle& file, char* buffer, size_t capacity, size_t& count) {
    DWORD n;
    if (!ReadFile(file.value, buffer, static_cast<DWORD>(capacity), &n, nullptr)) return last_error();
    count = n;
    return {};
}

std::error_code make_writable(const fs::path& path) {
    FileHandle target;
    target.value = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    FILE_BASIC_INFO info{};
    if (target.value == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandleEx(target.value, FileBasicInfo, &info, sizeof(info))) return last_error();
    if (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        return std::make_error_code(std::errc::invalid_argument);
    if (info.FileAttributes & FILE_ATTRIBUTE_READONLY) {
        info.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
        if (!info.FileAttributes) info.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        if (!SetFileInformationByHandle(target.value, FileBasicInfo, &info, sizeof(info))) return last_error();
    }
    return {};
}

std::error_code begin_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                            FileAccess, TempFile& file) {
    const auto target = parent.path / name;
    const auto tmp = parent.path / temp;
    DWORD attr = GetFileAttributesW(target.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        return std::make_error_code(std::errc::invalid_argument);
    file.value = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file.value == INVALID_HANDLE_VALUE) return last_error();
    file.attributes = attr;
    return {};
}

std::error_code finish_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                             FileAccess access, const TempFile& file, std::error_code ec) {
    const auto target = parent.path / name;
    const auto tmp = parent.path / temp;
    const DWORD attr = file.attributes;
    // Only workspace updates can clear the read-only flag of an old document.
    if (!ec && access == FileAccess::workspace && attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY))
        ec = make_writable(target);
    if (!ec && !MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) ec = last_error();
    if (ec) DeleteFileW(tmp.c_str());
    return ec;
}

std::error_code directory_names(const ParentDirectory& parent, std::vector<fs::path>& names) {
    std::error_code ec;
    for (fs::directory_iterator it(parent.path, ec), end; !ec && it != end; it.increment(ec))
        names.push_back(it->path().filename());
    return ec;
}

std::error_code create_stage(const ParentDirectory& parent, const fs::path& name) {
    if (!CreateDirectoryW((parent.path / name).c_str(), nullptr)) return last_error();
    return {};
}

std::error_code move_exclusive(const ParentDirectory& source, const fs::path& a,
                               const ParentDirectory& dest, const fs::path& b) {
    const auto file = source.path / a;
    DWORD attr = GetFileAttributesW(file.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return last_error();
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) || !(attr & FILE_ATTRIBUTE_DIRECTORY))
        return std::make_error_code(std::errc::not_a_directory);
    if (!MoveFileExW(file.c_str(), (dest.path / b).c_str(), 0)) return last_error();
    return {};
}

std::error_code check_entry(const ParentDirectory& parent, const fs::path& name, bool directory) {
    const auto path = parent.path / name;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return last_error();
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) || bool(attr & FILE_ATTRIBUTE_DIRECTORY) != directory)
        return std::make_error_code(std::errc::invalid_argument);
    return {};
}

std::error_code unlink_entry(const ParentDirectory& parent, const fs::path& name, bool directory) {
    const auto path = parent.path / name;
    if (directory) return RemoveDirectoryW(path.c_str()) ? std::error_code{} : last_error();
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY) {
        if (auto ec = make_writable(path)) return ec;
    }
    return DeleteFileW(path.c_str()) ? std::error_code{} : last_error();
}
}  // namespace caliper_workspace::files
