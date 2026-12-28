// The caller owns each NT handle until release or close and serializes access.
// A failure returns an empty handle or false.
#include <windows.h>
#include "compute/device/platform/handle_win.h"

namespace caliper_gfx {

void close_win32_handle(void* handle) noexcept {
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return;
    CloseHandle(static_cast<HANDLE>(handle));
}

Win32Handle duplicate_win32_handle(void* source_handle, std::string* error) {
    if (source_handle == nullptr || source_handle == INVALID_HANDLE_VALUE) {
        if (error) *error = "Cannot duplicate a null or invalid Win32 handle.";
        return {};
    }
    HANDLE dup = nullptr;
    const BOOL ok = DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(source_handle),
                                    GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    if (!ok) {
        const DWORD last_error = GetLastError();
        if (dup != nullptr && dup != INVALID_HANDLE_VALUE) {
            CloseHandle(dup);
        }
        if (error) {
            *error = "DuplicateHandle failed with Win32 error " +
                     std::to_string(static_cast<unsigned long>(last_error)) + ".";
        }
        return {};
    }
    if (dup == nullptr || dup == INVALID_HANDLE_VALUE) {
        if (error) {
            *error = "DuplicateHandle returned a null or invalid Win32 handle.";
        }
        return {};
    }
    return Win32Handle(dup);
}

void* current_module_handle() noexcept {
    return static_cast<void*>(GetModuleHandleW(nullptr));
}

bool process_handle_count(uint32_t* out_count) noexcept {
    if (!out_count) return false;
    DWORD count = 0;
    if (!GetProcessHandleCount(GetCurrentProcess(), &count)) return false;
    *out_count = static_cast<uint32_t>(count);
    return true;
}

}  // namespace caliper_gfx
