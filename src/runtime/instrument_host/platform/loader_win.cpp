#include "runtime/instrument_host/platform/loader.h"
#include "protocol/base/process_info.h"
#include <atomic>
#include <cstring>
#include <vector>
#include <windows.h>

namespace fs = std::filesystem;

namespace caliper_host {
void* lib_open(const char* path) {
    return (void*)LoadLibraryA(path);
}
void* lib_sym(void* h, const char* name) {
    return (void*)GetProcAddress((HMODULE)h, name);
}
std::string lib_error() {
    char buf[256] = {};
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, nullptr, GetLastError(),
                   0, buf, sizeof(buf), nullptr);
    return buf;
}

struct StampLock::State {
    State(const fs::path& lock_path, Mode mode) {
        const std::wstring wpath = lock_path.wstring();
        constexpr DWORD kShare =
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        h_ = CreateFileW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE, kShare,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE && mode == Mode::Shared) {
            // Read-only folder: open an existing lock file read-only so a
            // shared LockFileEx lock can still synchronize with writers.
            h_ = CreateFileW(wpath.c_str(), GENERIC_READ, kShare,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (h_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            const DWORD flags = mode == Mode::Exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0;
            // Every reader and writer locks the first byte, even on an empty file.
            locked_ = LockFileEx(h_, flags, 0, 1, 0, &ov) != 0;
        }
    }
    ~State() {
        if (h_ != INVALID_HANDLE_VALUE) {
            if (locked_) {
                OVERLAPPED ov{};
                UnlockFileEx(h_, 0, 1, 0, &ov);
            }
            CloseHandle(h_);
        }
    }
    std::lock_guard<std::mutex> process_{stamp_mutex()};
    HANDLE h_ = INVALID_HANDLE_VALUE;
    bool locked_ = false;
};

StampLock::StampLock(const fs::path& dir, Mode mode)
    : state_(std::make_unique<State>(dir / ".caliper-data.lock", mode)) {}
StampLock::~StampLock() = default;
bool StampLock::locked() const { return state_->locked_; }

toml::table read_stamp(const fs::path& stamp) {
    // Allow atomic replacement even if this filesystem does not support locks.
    const std::wstring wpath = stamp.wstring();
    HANDLE h = CreateFileW(
        wpath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string text;
    constexpr size_t kMaxStampBytes = 64 * 1024;
    char buf[1024];
    bool ok = false;
    for (;;) {
        DWORD got = 0;
        if (ReadFile(h, buf, (DWORD)sizeof(buf), &got, nullptr) == 0) break;
        if (got == 0) {
            ok = true;
            break;
        }
        if (text.size() + got > kMaxStampBytes) break;
        text.append(buf, got);
    }
    CloseHandle(h);
    if (!ok) return {};
    return toml::parse(text);
}
static std::wstring full_win_path(const fs::path& p) {
    const std::wstring raw = p.wstring();
    const DWORD needed = GetFullPathNameW(raw.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return raw;
    std::wstring out(needed, L'\0');
    const DWORD written = GetFullPathNameW(raw.c_str(), needed, out.data(), nullptr);
    if (written == 0 || written >= needed) return raw;
    out.resize(written);
    return out;
}

bool write_and_replace_stamp(const fs::path& stamp, const std::string& body) {
    static std::atomic<unsigned> counter{0};
    fs::path tmp = stamp;
    tmp += "." + std::to_string(caliper::platform::process_id()) + "." +
           std::to_string(counter.fetch_add(1)) + ".tmp";
    const std::wstring tmp_w = tmp.wstring();
    const std::wstring stamp_w = stamp.wstring();
    // Open with DELETE so the handle can rename itself in place without a
    // close-then-reopen window, and share all modes including DELETE.
    HANDLE h = CreateFileW(
        tmp_w.c_str(),
        GENERIC_WRITE | DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    const char* p = body.data();
    size_t remaining = body.size();
    while (remaining > 0) {
        DWORD written = 0;
        if (WriteFile(h, p, (DWORD)remaining, &written, nullptr) == 0 || written == 0) {
            CloseHandle(h);
            DeleteFileW(tmp_w.c_str());
            return false;
        }
        p += written;
        remaining -= written;
    }
    if (FlushFileBuffers(h) == 0) {
        CloseHandle(h);
        DeleteFileW(tmp_w.c_str());
        return false;
    }

    // Prefer FileRenameInfoEx with POSIX semantics (Windows 10 1607+ NTFS).
    // It replaces an existing target atomically even when another handle holds
    // the target open with FILE_SHARE_DELETE, leaving no temporary files behind.
    bool fallback_move = true;
#ifdef CALIPER_HAVE_FILE_RENAME_INFO_EX
    {
        const std::wstring dst_full = full_win_path(stamp);
        const size_t name_bytes = dst_full.size() * sizeof(wchar_t);
        const size_t buf_bytes =
            offsetof(FILE_RENAME_INFO, FileName) + name_bytes + sizeof(wchar_t);
        std::unique_ptr<unsigned char[]> buf(new unsigned char[buf_bytes]());
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buf.get());
        info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->RootDirectory = nullptr;
        info->FileNameLength = (DWORD)name_bytes;
        std::memcpy(info->FileName, dst_full.data(), name_bytes);

        if (SetFileInformationByHandle(h, FileRenameInfoEx, info, (DWORD)buf_bytes) != 0) {
            CloseHandle(h);
            return true;
        }
        const DWORD err = GetLastError();
        // Fall back to MoveFileExW only when the volume or OS does not support
        // FileRenameInfoEx. Other errors are real failures.
        fallback_move = (err == ERROR_INVALID_PARAMETER ||
                         err == ERROR_NOT_SUPPORTED ||
                         err == ERROR_INVALID_FUNCTION);
    }
#endif
    CloseHandle(h);
    if (fallback_move) {
        if (MoveFileExW(tmp_w.c_str(), stamp_w.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
            return true;
        }
    }
    DeleteFileW(tmp_w.c_str());
    return false;
}
}  // namespace caliper_host
