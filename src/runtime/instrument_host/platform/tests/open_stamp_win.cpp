#include "runtime/instrument_host/platform/tests/open_stamp.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "protocol/platform/process.h"
#include <doctest/doctest.h>
#include <windows.h>

void with_open_stamp(const std::filesystem::path& stamp, const std::function<void()>& update) {
    struct HandleGuard {
        HANDLE h = INVALID_HANDLE_VALUE;
        ~HandleGuard() {
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    };
    const std::wstring wstamp = stamp.wstring();
    HandleGuard held{CreateFileW(
        wstamp.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    REQUIRE(held.h != INVALID_HANDLE_VALUE);

    update();

    // The pre-existing handle still reads the unlinked schema-1 contents.
    char buf[256] = {};
    DWORD got = 0;
    CHECK(ReadFile(held.h, buf, (DWORD)(sizeof(buf) - 1), &got, nullptr) != 0);
    CHECK(std::string(buf, got).find("schema = 1") != std::string::npos);

}

TEST_CASE("instrument path keeps drive letters intact") {
    using caliper_host::split_instrument_path;
    CHECK(caliper::platform::path_list_separator() == ';');
    // A drive letter's colon is part of the folder on Windows.
    CHECK(split_instrument_path("C:\\a;D:\\b") == std::vector<std::string>{"C:\\a", "D:\\b"});
}
