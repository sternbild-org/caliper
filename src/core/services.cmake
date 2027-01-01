# Host services that also run without a renderer. Shared libraries load these
# archives through the embed interface, so each needs relocatable code.
include(src/core/workspace/target.cmake)
# The instrument host converts timestamps even when the builder is off.
include(src/core/platform/time.cmake)
include(src/core/platform/signal_handler.cmake)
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

# The sensor provider writes to FeedStore.
add_library(caliper_platform STATIC src/core/platform/device_query.cpp)
target_link_libraries(caliper_platform PRIVATE caliper_device)
if(APPLE)
    # The AppKit pressure monitor retains Cocoa objects with ARC.
    add_library(caliper_mouse_latency STATIC
        src/core/platform/mouse_latency.cpp
        src/core/platform/mouse_latency_mac.mm)
    target_include_directories(caliper_mouse_latency PUBLIC ${PROJECT_SOURCE_DIR}/src)
    target_compile_options(caliper_mouse_latency PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(caliper_mouse_latency PRIVATE glfw imgui "-framework Cocoa")
    target_sources(caliper_platform PRIVATE src/core/platform/feed_provider_mac.mm)
    target_link_libraries(caliper_platform PRIVATE caliper_stores
        "-framework Metal" "-framework Foundation" "-framework IOKit")
else()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_platform PRIVATE
            src/core/platform/mouse_latency.cpp
            src/core/platform/mouse_latency_linux.cpp)
        target_link_libraries(caliper_platform PRIVATE glfw imgui)
    else()
        target_sources(caliper_platform PRIVATE src/core/platform/mouse_latency_unsupported.cpp)
    endif()
    if(WIN32)
        # CallNtPowerInformation supplies the battery level.
        target_sources(caliper_platform PRIVATE src/core/platform/feed_provider_win.cpp)
        target_compile_definitions(caliper_platform PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_link_libraries(caliper_platform PRIVATE caliper_stores powrprof)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_platform PRIVATE
            src/core/platform/feed_provider_linux.cpp
            src/core/platform/feed_hwmon_linux.cpp
            src/core/platform/feed_nvml_linux.cpp)
        target_link_libraries(caliper_platform PRIVATE caliper_stores ${CMAKE_DL_LIBS})
    endif()
endif()
target_include_directories(caliper_platform PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(caliper_platform PUBLIC caliper::sdk)
set_target_properties(caliper_platform PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BUILD_TESTS)
    caliper_module_tests(jobs SOURCES src/core/jobs/tests/test_jobs.cpp
        src/core/jobs/tests/test_progress_watchdog.cpp LIBS caliper_jobs)
    target_include_directories(caliper_jobs_tests PRIVATE tests)
    # The cancellation cases measure elapsed time, thus they belong in the long entry.
    caliper_long_cases(caliper_jobs_tests)
    caliper_module_tests(platform KEEP_MAC SOURCES src/core/platform/tests/test_device.cpp
        LIBS caliper_platform caliper_stores)
    caliper_module_gpu_cases(caliper_platform_tests)
    if(UNIX)
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_signal_handler_posix.cpp)
        target_link_libraries(caliper_platform_tests PRIVATE caliper_signal_handler)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_mouse_latency_linux.cpp)
        target_include_directories(caliper_platform_tests PRIVATE tests)
        target_link_libraries(caliper_platform_tests PRIVATE imgui_backends)
    endif()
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
        set(_feed_header src/core/platform/tests/feed_${_feed_os}.h)
        target_sources(caliper_platform_tests PRIVATE ${_feed_header})
        configure_file(${_feed_header} feed_channels.h COPYONLY)
        target_include_directories(caliper_platform_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
        target_sources(caliper_platform_tests PRIVATE src/core/platform/tests/test_feed_provider.cpp)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_platform_tests PRIVATE
            src/core/platform/tests/test_feed_linux.cpp
            src/core/platform/tests/test_feed_provider_linux.cpp
            src/core/platform/tests/test_feed_hwmon_linux.cpp
            src/core/platform/tests/test_feed_read_linux.cpp)
    endif()

    if(APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_property(TARGET caliper_platform PROPERTY CALIPER_HAS_FEED_PROVIDER ON)
        # CTest must see the process exit after static destruction.
        add_executable(caliper_feed_exit_tests src/core/platform/tests/test_feed_exit.cpp)
        target_link_libraries(caliper_feed_exit_tests PRIVATE caliper_platform caliper_stores caliper_test_run_marker)
        add_test(NAME caliper_feed_exit_tests COMMAND caliper_feed_exit_tests)
        set_tests_properties(caliper_feed_exit_tests PROPERTIES LABELS module TIMEOUT 0
            ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_feed_exit_tests")
        caliper_headless_test(caliper_feed_exit_tests KEEP_MAC)
    endif()
    caliper_module_tests(stores KEEP_MAC SOURCES src/core/stores/tests/test_metrics_store.cpp
        src/core/stores/tests/test_feed_store.cpp src/core/stores/tests/test_artifact_store.cpp
        src/core/stores/tests/test_data_store.cpp src/core/stores/tests/test_store_lock.cpp
        src/core/stores/tests/test_sql_example.cpp LIBS caliper_stores caliper_test_run_marker)
endif()
