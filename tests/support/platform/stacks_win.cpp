#include "stacks.h"
#include <cstdio>
#include <exception>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vector>
namespace caliper_test {
// Windows reports a closed pipe as a write error.
void protect_report_pipe() {}

bool dump_thread_stacks() {
    // CDB is optional. Noninvasive attach with -pvr leaves the target running.
    std::wstring command = L"cdb.exe -pvr -pd -sins -netsyms:no -cf NUL -c \"~* k; q\" -p " +
                           std::to_wstring(GetCurrentProcessId());
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) return false;

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE reader = nullptr;
    HANDLE writer = nullptr;
    HANDLE handles[] = {input, nullptr};
    PROCESS_INFORMATION process{};
    bool started = false;
    if (input != INVALID_HANDLE_VALUE && CreatePipe(&reader, &writer, nullptr, 0)) {
        handles[1] = writer;
        startup.StartupInfo.hStdInput = input;
        startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = writer;
        started = SetHandleInformation(writer, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) &&
                  UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                            PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                            handles, sizeof(handles), nullptr, nullptr) &&
                  CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                 nullptr, nullptr, &startup.StartupInfo, &process);
    }
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (writer) CloseHandle(writer);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!started) {
        if (reader) CloseHandle(reader);
        return false;
    }

    CloseHandle(process.hThread);
    char buffer[4096];
    DWORD count = 0;
    while (ReadFile(reader, buffer, sizeof(buffer), &count, nullptr) && count > 0)
        std::fwrite(buffer, 1, count, stderr);
    CloseHandle(reader);
    DWORD status = 1;
    const bool ok = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(process.hProcess, &status) && status == 0;
    CloseHandle(process.hProcess);
    return ok;
}
}  // namespace caliper_test
