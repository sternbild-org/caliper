cmake_minimum_required(VERSION 3.18)
project(my_embedder LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    find_package(caliper-embed 2.0 CONFIG REQUIRED)
    enable_testing()
endif()

add_executable(my_embedder main.c version.c)
target_link_libraries(my_embedder PRIVATE caliper::embed)

add_executable(embed_version_tests tests/test_version.c version.c)
target_link_libraries(embed_version_tests PRIVATE caliper::embed)
add_test(NAME caliper_embed_version_example COMMAND embed_version_tests)
set_tests_properties(caliper_embed_version_example PROPERTIES LABELS "embed" TIMEOUT 0)
