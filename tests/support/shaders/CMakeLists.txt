# The browser job has no desktop dependencies. It uses the same CMake
# version range as the native project and builds only the CPU fixture.
cmake_minimum_required(VERSION 3.20...4.2)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(caliper_shader_fixtures LANGUAGES CXX)
    include(../../../src/gpu/colormaps/targets.cmake)
endif()

add_executable(caliper_colormap_cases colormap_cases_tool.cpp)
target_link_libraries(caliper_colormap_cases PRIVATE caliper_colormaps)
