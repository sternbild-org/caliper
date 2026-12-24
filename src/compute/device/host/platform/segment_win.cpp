#include "compute/device/host/host.h"

#include <windows.h>
#include <system_error>

namespace caliper::device::host {

bool shared_segments() { return true; }

std::shared_ptr<void> map(const SegmentSpec& spec, bool create, std::string& error) {
    if (spec.file) {
        error = "A Windows mapping requires a name in this logon session.";
        return {};
    }
    // Keep producer and viewer in this logon session. A backslash selects a namespace.
    if (spec.name.find('\\') != std::string::npos) {
        error = "Invalid mapping name.";
        return {};
    }
    // CreateFileMapping takes the high and low DWORDs of the byte count.
    ULARGE_INTEGER size{};
    size.QuadPart = spec.bytes;
    HANDLE mapping = create
        ? CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                             size.HighPart, size.LowPart, spec.name.c_str())
        : OpenFileMappingA(FILE_MAP_WRITE, FALSE, spec.name.c_str());
    const DWORD status = GetLastError();
    if (!mapping || (create && status == ERROR_ALREADY_EXISTS)) {
        if (mapping) CloseHandle(mapping);  // never overwrite another producer
        error = std::system_category().message(status);
        return {};
    }
    void* base = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, spec.bytes);
    if (!base) {
        error = std::system_category().message(GetLastError());
        CloseHandle(mapping);
        return {};
    }
    return {base, [mapping](void* p) {
        UnmapViewOfFile(p);
        CloseHandle(mapping);
    }};
}

}  // namespace caliper::device::host
