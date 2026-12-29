# caliper_builder_commands: the command layer of design/command-layer.md:
# the command model, the schema validator, the undo history, the journal, the
# registry with its approval policy, the queue and the descriptor table.
include(checked_input.cmake)
add_library(caliper_builder_commands STATIC
    command_table.cpp
    history.cpp
    journal.cpp
    permissions.cpp
    queue.cpp
    registry.cpp
    ${CALIPER_PAGE_COMMANDS})
target_include_directories(caliper_builder_commands PUBLIC "${CALIPER_BUILDER_INCLUDE_ROOT}")
target_link_libraries(caliper_builder_commands PUBLIC caliper_checked_input)
target_compile_features(caliper_builder_commands PUBLIC cxx_std_17)
include(../platform/time.cmake)
target_link_libraries(caliper_builder_commands PRIVATE caliper_system caliper_time)
if(WIN32)
    target_sources(caliper_builder_commands PRIVATE platform/command_files_win.cpp)
else()
    target_sources(caliper_builder_commands PRIVATE platform/command_files_posix.cpp)
endif()

caliper_builder_add_tests(commands
    SOURCES
        tests/test_checked_input.cpp
        tests/test_schema.cpp
        tests/test_command.cpp
        tests/test_history.cpp
        tests/test_journal.cpp
        tests/test_registry.cpp
        tests/test_queue.cpp
        tests/test_command_table.cpp
        tests/test_worked.cpp
        tests/test_permissions.cpp
    LIBS caliper_builder_commands caliper_builder_catalog)

if(TARGET caliper_builder_commands_tests)
    if(WIN32)
        target_sources(caliper_builder_commands_tests PRIVATE tests/platform/test_permissions_win.cpp)
    else()
        target_sources(caliper_builder_commands_tests PRIVATE tests/platform/test_permissions_posix.cpp)
    endif()
endif()

# No command has a former name, thus this program compiles the table with the
# synthetic names of tests/former_names. The table here replaces the member of
# the library.
if(BUILD_TESTS)
    caliper_builder_add_tests(former_names
        SOURCES
            tests/test_former_names.cpp
            tests/former_names/core/commands/former_names.gen.h
            command_table.cpp
        LIBS caliper_builder_commands)
    target_include_directories(caliper_builder_former_names_tests BEFORE PRIVATE tests/former_names)
endif()
