cmake_minimum_required(VERSION 3.18)
project(my_trainer LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    find_package(Caliper 0.1.0 CONFIG REQUIRED)
    enable_testing()
endif()

add_executable(my_trainer tests/main.cpp)
target_link_libraries(my_trainer PRIVATE Caliper::Caliper)
add_test(NAME caliper_cpp_tensor_views COMMAND my_trainer)
set_tests_properties(caliper_cpp_tensor_views PROPERTIES LABELS "cpp;sending" TIMEOUT 0)
