# caliper_builder_commands: the command layer of design/command-layer.md:
# the command model, the schema validator, the undo history, the journal, the
# registry with its approval policy, the queue and the descriptor table.
add_library(caliper_builder_commands STATIC
    command_table.cpp
    history.cpp
    journal.cpp
    permissions.cpp
    queue.cpp
    registry.cpp
    schema.cpp
    ${CALIPER_PAGE_COMMANDS})
target_include_directories(caliper_builder_commands PUBLIC "${CALIPER_BUILDER_INCLUDE_ROOT}")
target_link_libraries(caliper_builder_commands PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(caliper_builder_commands PUBLIC cxx_std_17)
include(../platform/time.cmake)
target_link_libraries(caliper_builder_commands PRIVATE caliper_system caliper_time)
if(WIN32)
    target_sources(caliper_builder_commands PRIVATE platform/command_files_win.cpp)
else()
    target_sources(caliper_builder_commands PRIVATE platform/command_files_posix.cpp)
endif()

# Prints the descriptor table, or regenerates command_table.json:
#   caliper-builder-command-table --write src/core/commands/command_table.json
add_executable(caliper-builder-command-table tools/dump_command_table.cpp)
target_link_libraries(caliper-builder-command-table PRIVATE caliper_builder_commands)

caliper_builder_add_tests(commands
    SOURCES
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
        target_sources(caliper_builder_commands_tests PRIVATE platform/tests/test_permissions_win.cpp)
    else()
        target_sources(caliper_builder_commands_tests PRIVATE platform/tests/test_permissions_posix.cpp)
    endif()
endif()
