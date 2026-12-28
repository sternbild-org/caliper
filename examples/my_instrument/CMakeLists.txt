# --8<-- [start:project]
cmake_minimum_required(VERSION 3.18)
project(my_instrument LANGUAGES CXX)
# --8<-- [end:project]

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # --8<-- [start:package]
    find_package(caliper-sdk 0.3 CONFIG REQUIRED)
    # --8<-- [end:package]
    enable_testing()
endif()

# --8<-- [start:target]
caliper_add_instrument(my_instrument
    SOURCES my_instrument.cpp
    MANIFEST my_instrument.caliper.toml
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/instruments")
# --8<-- [end:target]

add_executable(my_instrument_tests tests/test_instrument.cpp)
target_compile_features(my_instrument_tests PRIVATE cxx_std_20)
target_link_libraries(my_instrument_tests PRIVATE my_instrument caliper::sdk_testing)
set_target_properties(my_instrument_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/instruments>")
add_test(NAME caliper_instrument_example COMMAND my_instrument_tests)
set_tests_properties(caliper_instrument_example PROPERTIES LABELS module TIMEOUT 0)
if(TARGET caliper_headless_tests)
    caliper_headless_test(my_instrument_tests TESTS caliper_instrument_example)
endif()
