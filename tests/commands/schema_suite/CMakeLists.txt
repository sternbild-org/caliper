# Run the command validator on an external JSON Schema Test Suite checkout.
cmake_minimum_required(VERSION 3.20...4.2)
project(caliper_schema_suite LANGUAGES CXX)
enable_testing()

get_filename_component(root "../../.." ABSOLUTE)
set(cases "${JSON_SCHEMA_TEST_SUITE}/tests/draft2020-12")
if(NOT IS_DIRECTORY "${cases}")
    message(FATAL_ERROR "Set JSON_SCHEMA_TEST_SUITE to the root of the JSON Schema Test Suite.")
endif()

# Only assertion and applicator keywords affect the verdict. The registry expands references.
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -B -c
        "from tools.registry.registry_commands import SCHEMA_KEYWORDS, ANNOTATIONS; print(';'.join(sorted(SCHEMA_KEYWORDS.difference(ANNOTATIONS))))"
    WORKING_DIRECTORY "${root}"
    OUTPUT_VARIABLE keywords OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)

set(CALIPER_DEPENDENCIES_DECLARATIONS_ONLY ON)
include("${root}/cmake/Dependencies.cmake")
caliper_fetch_nlohmann_json()
add_executable(command_schema_suite suite.cpp "${root}/src/core/commands/schema.cpp")
target_compile_features(command_schema_suite PRIVATE cxx_std_17)
target_include_directories(command_schema_suite PRIVATE "${root}/src")
target_link_libraries(command_schema_suite PRIVATE nlohmann_json::nlohmann_json)
foreach(keyword IN LISTS keywords)
    add_test(NAME "command_schema_${keyword}" COMMAND command_schema_suite "${cases}/${keyword}.json")
endforeach()
