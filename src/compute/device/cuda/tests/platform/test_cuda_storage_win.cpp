#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../../../../../tests/support/test_temp.h"
#include <doctest/doctest.h>

#include "compute/device/cuda/cuda_storage.h"
#include "compute/device/platform/handle_win.h"
#include "compute/device/cuda/cuda_driver.h"

#include <cstdint>
#include <limits>
#include <string>
#include <utility>

TEST_CASE("Win32Handle ownership and CUDA runtime loader behave safely on Windows") {
    using caliper_gfx::Win32Handle;

    // Empty and INVALID_HANDLE_VALUE sentinels normalize to empty without closing.
    Win32Handle empty;
    CHECK_FALSE(empty);
    CHECK_FALSE(empty.valid());
    CHECK(empty.get() == nullptr);
    CHECK(empty.release() == nullptr);

    void* const invalid_sentinel = reinterpret_cast<void*>(static_cast<std::intptr_t>(-1));
    Win32Handle sentinel(invalid_sentinel);
    CHECK_FALSE(sentinel);
    CHECK_FALSE(sentinel.valid());
    CHECK(sentinel.get() == nullptr);
    caliper_gfx::close_win32_handle(nullptr);
    caliper_gfx::close_win32_handle(invalid_sentinel);

    std::string error;
    Win32Handle dup_null = caliper_gfx::duplicate_win32_handle(nullptr, &error);
    CHECK_FALSE(dup_null.valid());
    CHECK_FALSE(error.empty());
    error.clear();
    Win32Handle dup_invalid = caliper_gfx::duplicate_win32_handle(invalid_sentinel, &error);
    CHECK_FALSE(dup_invalid.valid());
    CHECK_FALSE(error.empty());
    CHECK(caliper_gfx::current_module_handle() != nullptr);

    // A named event exists until its last handle closes. The process handle
    // count also includes unrelated threads, such as the test observer.
    const auto name = caliper_test::unique_temp_path("caliper-event").filename().wstring();
    Win32Handle event(CreateEventW(nullptr, TRUE, FALSE, name.c_str()));
    const DWORD created = GetLastError();
    REQUIRE(event.valid());
    REQUIRE(created != ERROR_ALREADY_EXISTS);
    {
        error.clear();
        Win32Handle h1 = caliper_gfx::duplicate_win32_handle(event.get(), &error);
        REQUIRE_MESSAGE(h1, error);
        CHECK(h1.valid());
        CHECK(h1.get() != nullptr);
        CHECK(h1.get() != event.get());
        CHECK(h1.get() != invalid_sentinel);

        void* const raw = h1.get();
        Win32Handle h2(std::move(h1));
        CHECK_FALSE(h1);
        CHECK(h2.get() == raw);

        Win32Handle h3;
        h3 = std::move(h2);
        CHECK_FALSE(h2);
        CHECK(h3.get() == raw);

        void* const released = h3.release();
        CHECK_FALSE(h3);
        CHECK(released == raw);
        h3.reset(released);
        CHECK(h3.get() == raw);
        h3.reset();
        CHECK_FALSE(h3);
    }

    uint32_t count = 0;
    REQUIRE(caliper_gfx::process_handle_count(&count));
    CHECK(count > 0);
    {
        Win32Handle duplicate = caliper_gfx::duplicate_win32_handle(event.get(), &error);
        REQUIRE_MESSAGE(duplicate, error);
        event.reset();
        // The duplicate must keep the event alive until its destructor runs.
        Win32Handle observer(OpenEventW(SYNCHRONIZE, FALSE, name.c_str()));
        REQUIRE(observer.valid());
    }
    Win32Handle remaining(OpenEventW(SYNCHRONIZE, FALSE, name.c_str()));
    const DWORD closed = GetLastError();
    CHECK_FALSE(remaining.valid());
    CHECK(closed == ERROR_FILE_NOT_FOUND);

    // Probing nvcuda.dll from System32 must never crash when absent on GPU-less hosts.
    const caliper_host::cudadrv::Api* core = caliper_host::cudadrv::api();
    const caliper_host::cudadrv::HostApi& host = caliper_host::cudadrv::host_api();
    if (core != nullptr) {
        CHECK(core->ok);
        CHECK(core->cuInit != nullptr);
        CHECK(core->cuDeviceGetUuid != nullptr);
    }
    if (host.ok) {
        CHECK(host.cuInit != nullptr);
        CHECK(host.cuDeviceGet != nullptr);
        CHECK(host.cuDeviceGetUuid != nullptr);
        CHECK(host.cuImportExternalMemory != nullptr);
    } else {
        CHECK(host.cuInit == nullptr);
        error.clear();
        CHECK_FALSE(static_cast<bool>(caliper_producer_linux::CudaStorage::create(0, &error)));
        CHECK_FALSE(error.empty());
    }
}
