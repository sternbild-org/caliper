# Shared libraries use the same paths and digest as the executables.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(platform/services.cmake)
add_library(caliper_app_paths STATIC base/app_paths.cpp platform/paths_${CALIPER_OS}.cpp)
target_link_libraries(caliper_app_paths PUBLIC caliper_system)
add_library(caliper_sha256 STATIC base/sha256.cpp)
add_library(caliper_thread_role STATIC base/thread_role.cpp)
foreach(target caliper_app_paths caliper_sha256 caliper_thread_role)
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}/src)
endforeach()

add_subdirectory(net)

if(BUILD_TESTS)
    caliper_module_tests(net KEEP_MAC
        SOURCES net/tests/test_net_wire.cpp
            net/tests/test_ws_handshake.cpp
            net/tests/test_ws_frame.cpp
            net/tests/test_ws_poll.cpp
            net/tests/test_ws_output.cpp
            net/tests/test_ws_exchange.cpp
            net/tests/test_ws_reader.cpp
            net/tests/test_ws_url.cpp
        LIBS caliper_net)
    # The socket fixtures use POSIX file descriptors and loopback sockets.
    if(NOT WIN32)
        target_sources(caliper_net_tests PRIVATE net/tests/platform/test_net_ws_posix.cpp
            net/tests/test_net_hub_32.cpp)
        # Concurrent traffic changes the backpressure seen by these peers.
        set_tests_properties(caliper_net_tests PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()
