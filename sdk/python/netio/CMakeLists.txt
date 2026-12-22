# caliper._netio on its own: the native sender of caliper.serve() built from
# sdk/python/src/_netio.cpp and src/protocol/net (caliper_net) with nothing else of the
# project, so it builds in seconds. tools/build_netio.py runs it and puts the
# module in sdk/python/caliper/, where PYTHONPATH=sdk/python finds it. The wheel builds
# the same module from sdk/python/CMakeLists.txt.
#
#   cmake -S sdk/python/netio -B build/netio -G Ninja -DPython_EXECUTABLE=.venv/bin/python
#   cmake --build build/netio
#
# -DNETIO_ASAN=ON builds it and the caliper_net tests (netio_net_tests) with
# AddressSanitizer.
cmake_minimum_required(VERSION 3.20)
# For macOS 14.0 (Sonoma) or later, as the core build (before project()).
include(${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/CaliperMacOSTarget.cmake)
project(caliper_netio LANGUAGES CXX)

get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
option(NETIO_ASAN "Build with AddressSanitizer" OFF)
if(NETIO_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
endif()

find_package(Python 3.12 COMPONENTS Interpreter Development.Module REQUIRED)
execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE nanobind_ROOT)
find_package(nanobind CONFIG REQUIRED)

add_subdirectory("${REPO}/src/protocol/net" net EXCLUDE_FROM_ALL)

nanobind_add_module(_netio NB_STATIC ${REPO}/sdk/python/src/_netio.cpp)
target_link_libraries(_netio PRIVATE caliper_sender)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The Linux binding exposes the shared slot capability to Caliper Py.
    add_subdirectory("${REPO}/src/compute/device" device)
    target_link_libraries(_netio PRIVATE caliper_device)
endif()
if(APPLE)
    target_link_options(_netio PRIVATE "LINKER:-exported_symbol,_PyInit__netio")
endif()
set_target_properties(_netio PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)

# The sender tests use only the wire codec and transport. The live wire
# suite needs the hub and the runtime, which this build omits.
if(NETIO_ASAN AND EXISTS ${REPO}/src/protocol/net/tests/test_net_wire.cpp)
    if(NOT COMMAND caliper_fetch_doctest)
        set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
        include(${REPO}/cmake/Dependencies.cmake)
        unset(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY)
    endif()
    caliper_fetch_doctest()
    add_executable(netio_net_tests ${REPO}/tests/support/builder/test_main.cpp
        ${REPO}/src/protocol/net/tests/test_net_wire.cpp ${REPO}/src/protocol/net/tests/platform/test_net_ws_posix.cpp)
    target_compile_definitions(netio_net_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${REPO}")
    target_link_libraries(netio_net_tests PRIVATE caliper_sender doctest::doctest)
endif()
