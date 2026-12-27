cmake_minimum_required(VERSION 3.18)
project(my_viewer LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    find_package(Caliper 0.1.0 CONFIG REQUIRED COMPONENTS Embed)
endif()

add_executable(my_viewer main.cpp)
target_link_libraries(my_viewer PRIVATE Caliper::Embed)
