# tools/package/build_netio.py builds the native sender of caliper.serve() in isolation.
# It puts the module in sdk/python/caliper/ for PYTHONPATH=sdk/python.
#
#   cmake -S sdk/python/netio -B build/netio -G Ninja -DPython_EXECUTABLE=.venv/bin/python
#   cmake --build build/netio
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

find_package(Python 3.12 COMPONENTS Interpreter Development.Module REQUIRED)
execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE nanobind_ROOT)
find_package(nanobind CONFIG REQUIRED)

add_subdirectory("${REPO}/src/protocol/net" net EXCLUDE_FROM_ALL)

if(APPLE)
    # The platform adapter owns Objective-C buffer objects.
    enable_language(OBJCXX)
endif()
add_subdirectory("${REPO}/src/compute/device" device)
include("${REPO}/cmake/CaliperNanobind.cmake")
include(module.cmake)
set_target_properties(_netio PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
