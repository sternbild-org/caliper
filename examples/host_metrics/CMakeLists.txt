cmake_minimum_required(VERSION 3.18)
project(host_metrics LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    find_package(caliper-embed 2.0 CONFIG REQUIRED)
endif()

add_executable(host_metrics main.c)
target_link_libraries(host_metrics PRIVATE caliper::embed)
