# --8<-- [start:project]
cmake_minimum_required(VERSION 3.18)
project(my_viewer LANGUAGES CXX)
# --8<-- [end:project]

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # --8<-- [start:package]
    find_package(Caliper 0.1.0 CONFIG REQUIRED COMPONENTS Embed)
    # --8<-- [end:package]
endif()

# --8<-- [start:target]
add_executable(my_viewer main.cpp)
target_link_libraries(my_viewer PRIVATE Caliper::Embed)
# --8<-- [end:target]
