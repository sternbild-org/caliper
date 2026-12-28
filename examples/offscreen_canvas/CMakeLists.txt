# --8<-- [start:project]
cmake_minimum_required(VERSION 3.18)
project(my_embedder LANGUAGES C CXX)
# --8<-- [end:project]

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    # --8<-- [start:package]
    find_package(caliper-embed 2.0 CONFIG REQUIRED)
    # --8<-- [end:package]
    enable_testing()
endif()

# --8<-- [start:target]
add_executable(my_embedder main.c version.c)
target_link_libraries(my_embedder PRIVATE caliper::embed)
# --8<-- [end:target]

add_executable(embed_version_tests tests/test_version.c version.c)
# The test supplies the version function and needs only the public headers.
target_include_directories(embed_version_tests PRIVATE "$<TARGET_PROPERTY:caliper::embed,INTERFACE_INCLUDE_DIRECTORIES>")
add_test(NAME caliper_embed_version_example COMMAND embed_version_tests)
set_tests_properties(caliper_embed_version_example PROPERTIES LABELS "embed" TIMEOUT 0)
