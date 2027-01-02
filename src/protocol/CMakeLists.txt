# Shared libraries use the same paths and digest as the executables.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(platform/services.cmake)
target_sources(caliper_system PRIVATE platform/whole_file.cpp)
if(WIN32)
    target_sources(caliper_system PRIVATE platform/whole_file_win.cpp)
else()
    target_sources(caliper_system PRIVATE platform/whole_file_posix.cpp)
endif()
add_library(caliper_app_paths STATIC base/app_paths.cpp platform/paths_${CALIPER_OS}.cpp)
target_link_libraries(caliper_app_paths PUBLIC caliper_system)
add_library(caliper_sha256 STATIC base/sha256.cpp)
add_library(caliper_thread_role STATIC base/thread_role.cpp)
foreach(target caliper_app_paths caliper_sha256 caliper_thread_role)
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}/src)
endforeach()

add_subdirectory(net)

if(BUILD_TESTS)
    # The budget rules sit in base. The RAM probe of each host sits in platform.
    # Both suites set environment variables through the shared fixture.
    caliper_module_tests(machine_budget KEEP_MAC SOURCES base/tests/test_machine_budget.cpp
        LIBS caliper_system)
    target_include_directories(caliper_machine_budget_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
    if(UNIX)
        caliper_module_tests(system KEEP_MAC SOURCES platform/tests/test_physical_ram_posix.cpp
            platform/tests/test_whole_file.cpp
            LIBS caliper_system)
        target_include_directories(caliper_system_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
    endif()

    caliper_module_tests(net KEEP_MAC
        SOURCES net/tests/test_net_wire.cpp
            net/tests/test_ws_handshake.cpp
            net/tests/test_ws_frame.cpp
            net/tests/test_ws_poll.cpp
            net/tests/test_ws_output.cpp
            net/tests/test_ws_send_queue.cpp
            net/tests/test_ws_exchange.cpp
            net/tests/test_ws_reader.cpp
            net/tests/test_ws_url.cpp
            net/tests/test_ws_connection.cpp
            net/tests/test_ws_close_reason.cpp
            net/tests/test_ws_client.cpp
            net/tests/test_ws_server.cpp
        LIBS caliper_net)
    # The connection test uses the socket types that CMake selects for the transport.
    target_include_directories(caliper_net_tests PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/net)
    if(WIN32)
        # The macros min and max of the Windows headers conflict with the standard library.
        target_compile_definitions(caliper_net_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    endif()
    # The socket fixtures use POSIX file descriptors and loopback sockets.
    if(NOT WIN32)
        target_sources(caliper_net_tests PRIVATE net/tests/platform/test_net_ws_posix.cpp
            net/tests/test_net_hub_32.cpp)
        # Concurrent traffic changes the backpressure seen by these peers.
        set_tests_properties(caliper_net_tests PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()
