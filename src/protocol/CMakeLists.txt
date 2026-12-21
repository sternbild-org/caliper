# Shared libraries use the same paths, digest and driver as the executables.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(platform/services.cmake)
add_library(caliper_app_paths STATIC base/app_paths.cpp platform/paths_${CALIPER_OS}.cpp)
target_link_libraries(caliper_app_paths PUBLIC caliper_system)
add_library(caliper_sha256 STATIC base/sha256.cpp)
foreach(target caliper_app_paths caliper_sha256)
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}/src)
endforeach()

# Metal uses no CUDA driver. The other backends load the driver at run time.
if(NOT APPLE)
    add_library(caliper_cuda_driver STATIC base/cuda_driver.cpp)
    target_include_directories(caliper_cuda_driver PUBLIC ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(caliper_cuda_driver PRIVATE caliper_system)
endif()

add_subdirectory(net)

if(BUILD_TESTS)
    caliper_module_tests(net
        SOURCES net/tests/test_net_wire.cpp
        LIBS caliper_net)
    # The socket fixtures use POSIX file descriptors and loopback sockets.
    if(NOT WIN32)
        target_sources(caliper_net_tests PRIVATE net/platform/test_net_ws_posix.cpp net/tests/test_net_hub_32.cpp)
        # Concurrent traffic changes the backpressure seen by these peers.
        set_tests_properties(caliper_net_tests PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()
