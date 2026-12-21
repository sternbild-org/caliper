# caliper_builder_programs: the sandbox of GPU programs
# (design/gpu-programs.md, Sandbox; include/caliper_builder/programs/sandbox.h).
# The editor's program commands, the producer runtime in the script and the
# viewer run the same checks. It needs only the standard library and
# the header-only value types of blueprint/program.h (with nlohmann_json), and it
# links the runtime WGSL compiler caliper::wgsl when the build has it.
# pieces.cpp holds the names, imports, hash, composer and checks of pieces
# (design/programmable-graphics.md), which the browser module also compiles,
# and programs_text.cmake embeds the draw prelude and the lib modules for it.
include("${CMAKE_CURRENT_SOURCE_DIR}/programs_text.cmake")
caliper_programs_text_source(_caliper_programs_text_cpp)
add_library(caliper_programs STATIC sandbox.cpp pieces.cpp piece_checks.cpp compose_derive.cpp compose_draw.cpp
            piece_reflection.cpp "${_caliper_programs_text_cpp}")
target_include_directories(caliper_programs PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_link_libraries(caliper_programs PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(caliper_programs PUBLIC cxx_std_17)
# The producer and the native modules link the archive into shared libraries.
set_target_properties(caliper_programs PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(TARGET caliper::wgsl)
    target_link_libraries(caliper_programs PRIVATE caliper::wgsl)
    target_compile_definitions(caliper_programs PRIVATE CALIPER_BUILDER_PROGRAMS_HAVE_WGSL=1)
endif()
if(NOT MSVC)
    target_compile_options(caliper_programs PRIVATE -Wall -Wextra)
endif()

if(BUILD_TESTS)
    # The embedded library must match its source files on disk.
    add_executable(caliper_builder_programs_tests tests/test_sandbox.cpp tests/test_pieces.cpp
        tests/test_compose_derive.cpp tests/test_compose_draw.cpp)
    target_link_libraries(caliper_builder_programs_tests PRIVATE caliper_programs caliper_builder_test_main)
    target_compile_definitions(caliper_builder_programs_tests PRIVATE
        CALIPER_PROGRAMS_LIBRARY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/library")
    add_test(NAME builder_programs COMMAND caliper_builder_programs_tests)
    # Zero disables the CTest deadline.
    set_tests_properties(builder_programs PROPERTIES TIMEOUT 0)
endif()
