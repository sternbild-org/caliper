# Host services that also run without a renderer. Shared libraries load these
# archives through the embed interface, so each needs relocatable code.
include(src/core/workspace/target.cmake)
add_library(caliper_crash_guard STATIC src/core/platform/crash_guard.cpp)
if(WIN32)
    target_sources(caliper_crash_guard PRIVATE src/core/platform/crash_guard_win.cpp)
else()
    target_sources(caliper_crash_guard PRIVATE src/core/platform/crash_guard_posix.cpp)
endif()
add_library(caliper_jobs STATIC src/core/jobs/job_system.cpp)
add_library(caliper_stores STATIC
    src/core/stores/metrics_store.cpp src/core/stores/feed_store.cpp
    src/core/stores/artifact_store.cpp src/core/stores/data_store.cpp
    src/core/stores/export_service.cpp)
foreach(target caliper_workspace_files caliper_crash_guard caliper_jobs caliper_stores)
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}/src)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()
target_link_libraries(caliper_jobs PUBLIC caliper::sdk caliper_system PRIVATE caliper_crash_guard)
# DuckDB types stay behind the store implementations. The image exporter
# uses stb, and the artifact store names content by its digest.
target_include_directories(caliper_stores PRIVATE ${THIRD_PARTY_DIR}/stb)
target_link_libraries(caliper_stores PUBLIC caliper::sdk
    PRIVATE caliper_system caliper_sha256 ${CALIPER_DUCKDB_LIBS})

# The model runner and the instrument host start children through the
# native process API. Neither needs the other's session or rendering code.
include(src/core/platform/spawn.cmake)
if(WIN32)
    add_library(caliper_child_process STATIC src/core/platform/child_process_win.cpp)
    target_compile_definitions(caliper_child_process PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    add_library(caliper_child_process STATIC src/core/platform/child_process_posix.cpp)
    target_link_libraries(caliper_child_process PRIVATE caliper_spawn)
endif()
target_include_directories(caliper_child_process PUBLIC ${PROJECT_SOURCE_DIR}/src)

# The POSIX service channel carries file descriptors between host processes.
if(UNIX)
    target_sources(caliper_stores PRIVATE src/core/stores/platform/service_channel_posix.cpp
        src/core/stores/platform/query_files_posix.cpp)
    if(APPLE)
        target_sources(caliper_stores PRIVATE src/core/stores/platform/descriptor_mac.cpp)
    else()
        target_sources(caliper_stores PRIVATE src/core/stores/platform/descriptor_linux.cpp)
    endif()
else()
    target_sources(caliper_stores PRIVATE src/core/stores/platform/query_files_win.cpp)
endif()

# The sensor provider writes to FeedStore. Linux only queries the device.
if(APPLE)
    # The event tap measures input on the Mac and retains Cocoa objects with ARC.
    add_library(caliper_mouse_latency STATIC src/core/platform/mouse_latency_mac.mm)
    target_include_directories(caliper_mouse_latency PUBLIC ${PROJECT_SOURCE_DIR}/src)
    target_compile_options(caliper_mouse_latency PRIVATE -fobjc-arc)
    target_link_libraries(caliper_mouse_latency PRIVATE glfw imgui "-framework Cocoa")
    add_library(caliper_platform STATIC src/core/platform/device_query_apple.mm
        src/core/platform/feed_provider_mac.mm)
    target_link_libraries(caliper_platform PRIVATE caliper_stores
        "-framework Metal" "-framework Foundation" "-framework IOKit")
else()
    add_library(caliper_platform STATIC src/core/platform/device_query_cuda.cpp)
    # Only the Cocoa event tap can identify the native time of an input.
    target_sources(caliper_platform PRIVATE src/core/platform/mouse_latency_unsupported.cpp)
    target_link_libraries(caliper_platform PUBLIC caliper_cuda_driver)
    if(WIN32)
        # CallNtPowerInformation supplies the battery level.
        target_sources(caliper_platform PRIVATE src/core/platform/feed_provider_win.cpp
            src/core/platform/device_probe_win.cpp)
        target_compile_definitions(caliper_platform PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_link_libraries(caliper_platform PRIVATE caliper_stores powrprof)
    else()
        target_sources(caliper_platform PRIVATE src/core/platform/device_probe_linux.cpp)
    endif()
endif()
target_include_directories(caliper_platform PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(caliper_platform PUBLIC caliper::sdk)
set_target_properties(caliper_platform PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BUILD_TESTS)
    caliper_module_tests(jobs SOURCES src/core/jobs/tests/test_jobs.cpp
        src/core/jobs/tests/test_progress_watchdog.cpp LIBS caliper_jobs)
    target_include_directories(caliper_jobs_tests PRIVATE tests)
    # The cancellation cases measure elapsed time and belong in the nightly lane.
    caliper_nightly_cases(caliper_jobs_tests)
    caliper_module_tests(platform SOURCES src/core/platform/tests/test_device.cpp
        LIBS caliper_platform caliper_stores)
    if(APPLE)
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_device_mac.cpp)
    else()
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_device_cuda.cpp)
    endif()
    if(APPLE OR WIN32)
        # Each provider guarantees a different set of live sensor channels.
        if(APPLE)
            set(_feed_os mac)
        else()
            set(_feed_os win)
        endif()
        configure_file(src/core/platform/tests/feed_${_feed_os}.h feed_channels.h COPYONLY)
        target_include_directories(caliper_platform_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_feed_provider.cpp)
    else()
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_feed_linux.cpp)
    endif()
    caliper_module_tests(stores SOURCES src/core/stores/tests/test_metrics_store.cpp
        src/core/stores/tests/test_feed_store.cpp src/core/stores/tests/test_artifact_store.cpp
        src/core/stores/tests/test_data_store.cpp LIBS caliper_stores caliper_test_run_marker)


    # The pressure cases coordinate jobs and the network relay in one process.
    caliper_module_tests(machine_budget SOURCES tests/commands/test_machine_budget.cpp
        LIBS caliper_jobs caliper_net)

    target_include_directories(caliper_machine_budget_tests PRIVATE tests)
    # The device override applies to both Metal limits or to the CUDA total.
    if(APPLE)
        target_sources(caliper_machine_budget_tests PRIVATE tests/commands/platform/budget_mac.cpp)
    else()
        target_sources(caliper_machine_budget_tests PRIVATE tests/commands/platform/budget_cuda.cpp)
    endif()
    # The relay fixture uses POSIX sockets. Only Linux can poll PSI descriptors.
    if(UNIX)
        target_sources(caliper_machine_budget_tests PRIVATE tests/commands/platform/test_pressure_posix.cpp)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_machine_budget_tests PRIVATE tests/commands/platform/test_pressure_linux.cpp)
    endif()
endif()
