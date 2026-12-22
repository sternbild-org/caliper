# Shared libraries use the same paths and digest as the executables.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(platform/services.cmake)
add_library(caliper_app_paths STATIC base/app_paths.cpp platform/paths_${CALIPER_OS}.cpp)
target_link_libraries(caliper_app_paths PUBLIC caliper_system)
add_library(caliper_sha256 STATIC base/sha256.cpp)
foreach(target caliper_app_paths caliper_sha256)
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}/src)
endforeach()

add_subdirectory(net)

if(BUILD_TESTS)
    caliper_module_tests(whole_file SOURCES platform/tests/test_whole_file.cpp LIBS caliper_system)
    target_include_directories(caliper_whole_file_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    if(UNIX)
        target_sources(caliper_whole_file_tests PRIVATE platform/tests/test_whole_file_posix.cpp)
    endif()
    caliper_module_tests(net
        SOURCES net/tests/test_net_wire.cpp
        LIBS caliper_net)
    # The socket fixtures use POSIX file descriptors and loopback sockets.
    if(NOT WIN32)
        target_sources(caliper_net_tests PRIVATE net/tests/platform/test_net_ws_posix.cpp net/tests/test_net_hub_32.cpp)
        # Concurrent traffic changes the backpressure seen by these peers.
        set_tests_properties(caliper_net_tests PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()
