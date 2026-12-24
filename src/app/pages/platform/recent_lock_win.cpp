#include "app/pages/platform/recent_lock.h"
#include <windows.h>
#include <cwctype>

namespace caliper_host {
namespace {
struct ProjectMutex final : ProjectLock {
    HANDLE handle = nullptr;
    bool locked = false;
    ~ProjectMutex() override {
        if (locked) ReleaseMutex(handle);
        if (handle) CloseHandle(handle);
    }
};
}

std::unique_ptr<ProjectLock> lock_projects(const std::filesystem::path& dir, std::string* why, bool* busy) {
    auto lock = std::make_unique<ProjectMutex>();
    std::error_code ec;
    // The FNV-1a offset and prime preserve the mutex name across app versions.
    auto name = std::filesystem::weakly_canonical(dir, ec).wstring();
    if (ec) { if (why) *why = ec.message(); return {}; }
    std::uint64_t hash = 14695981039346656037ull;
    for (wchar_t c : name) { hash ^= static_cast<std::uint64_t>(std::towlower(c)); hash *= 1099511628211ull; }
    const auto mutex_name = L"Local\\CaliperRecentProjects-" + std::to_wstring(hash);
    lock->handle = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    if (lock->handle) {
        const DWORD result = WaitForSingleObject(lock->handle, busy ? 0 : INFINITE);
        lock->locked = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        if (busy && result == WAIT_TIMEOUT) *busy = true;
    }
    if (lock->locked) return lock;
    if (why) *why = std::system_category().message(static_cast<int>(GetLastError()));
    return {};
}
}
