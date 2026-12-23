# caliper_builder_commands: the command layer of design/command-layer.md:
# the command model, the schema validator, the undo history, the journal, the
# registry with its approval policy, the queue and the descriptor table.
add_library(caliper_builder_commands STATIC
    command.cpp
    command_table.cpp
    history.cpp
    journal.cpp
    permissions.cpp
    queue.cpp
    registry.cpp
    schema.cpp
    sha256.cpp)
target_include_directories(caliper_builder_commands PUBLIC "${CALIPER_BUILDER_INCLUDE_ROOT}")
target_link_libraries(caliper_builder_commands PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(caliper_builder_commands PUBLIC cxx_std_17)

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
