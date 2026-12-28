# The inline chat settings (src/app/builder/agent_settings.h,
# design/widget-agent.md, Presets), included from the top-level CMakeLists.txt
# after the widget surface. Built only with CALIPER_WITH_BUILDER.
#
#   caliper_agent_settings        the settings' state, widget-agent.json, the
#                                 sidecar's start-up options, the probe, the
#                                 layout and the ImGui side; the widget
#                                 surface's library links it, since the app's
#                                 agent is made from it (inline_chat_app.cpp)
#   caliper-agent-settings-shot   a development tool, not installed: the
#                                 settings drawn offscreen in a named state,
#                                 with an in-memory key store and a fake model
#                                 server on loopback, a PNG
#   caliper_agent_settings_tests  ctest caliper_agent_settings (headless),
#                                 caliper_agent_settings_agent (List and Probe
#                                 through caliper-agent against the fake
#                                 server; skipped without
#                                 CALIPER_BUILDER_TEST_PYTHON) and
#                                 caliper_agent_settings_gpu (the shot tool as
#                                 a process); caliper_agent_settings_app (the
#                                 hidden app revokes the old agent's access
#                                 when the model changes)
if(NOT TARGET caliper_widget_surface)
    return()
endif()

set(_settings_dir ${CMAKE_SOURCE_DIR}/src/app/builder)
add_library(caliper_agent_settings STATIC ${_settings_dir}/agent_settings.cpp)
target_include_directories(caliper_agent_settings PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_agent_settings PUBLIC caliper_blueprint_runtime caliper_builder_session caliper_builder_acp
    caliper_builder_agent caliper_builder_mcp caliper_cli_setup caliper_desktop_settings)
set_target_properties(caliper_agent_settings PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_agent_settings PRIVATE -Wall -Wextra)
endif()
target_link_libraries(caliper_widget_surface PUBLIC caliper_agent_settings)

if(NOT WIN32)
    add_executable(caliper-agent-settings-shot ${_settings_dir}/agent_settings_shot_main.cpp)
    target_link_libraries(caliper-agent-settings-shot PRIVATE caliper_widget_surface caliper_cli_setup)
    set_target_properties(caliper-agent-settings-shot PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    caliper_blueprint_runtime_fonts(caliper-agent-settings-shot)
endif()

if(BUILD_TESTS AND TARGET doctest::doctest AND NOT WIN32)
    add_executable(caliper_agent_settings_tests
        ${_settings_dir}/tests/test_main.cpp
        ${_settings_dir}/tests/test_settings_examples.cpp
        ${_settings_dir}/tests/test_agent_choices.cpp
        ${_settings_dir}/tests/test_agent_demos.cpp
        ${_settings_dir}/tests/test_agent_probes.cpp
        ${_settings_dir}/tests/test_agent_settings.cpp
        ${_settings_dir}/tests/test_agent_settings_shot.cpp
        ${_settings_dir}/tests/test_agent_setup.cpp
        ${CMAKE_SOURCE_DIR}/src/app/shell/tests/test_desktop_settings.cpp
        ${CMAKE_SOURCE_DIR}/src/runtime/ui/tests/test_sternbild_theme.cpp)
    target_link_libraries(caliper_agent_settings_tests PRIVATE caliper_widget_surface caliper_test_support
        caliper_builder_duckdb)
    target_include_directories(caliper_agent_settings_tests PRIVATE ${THIRD_PARTY_DIR}/stb
        ${CMAKE_SOURCE_DIR}/src/runtime/blueprint_runtime/tests ${CMAKE_SOURCE_DIR}/tests)
    target_compile_definitions(caliper_agent_settings_tests PRIVATE
        CALIPER_BLUEPRINT_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/agent-settings-test-tmp"
        CALIPER_BLUEPRINT_FIXTURES="${CMAKE_SOURCE_DIR}/src/core/blueprint/tests/fixtures"
        CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_REPO_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_BUILDER_TEST_PYTHON="${CALIPER_BUILDER_TEST_PYTHON}"
        CALIPER_AGENT_SETTINGS_SHOT_EXE="$<TARGET_FILE:caliper-agent-settings-shot>")
    set_target_properties(caliper_agent_settings_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_agent_settings_tests caliper-agent-settings-shot)
    add_test(NAME caliper_agent_settings COMMAND caliper_agent_settings_tests --test-suite=settings)
    add_test(NAME caliper_agent_settings_agent COMMAND caliper_agent_settings_tests --test-suite=agent)
    add_test(NAME caliper_agent_settings_gpu COMMAND caliper_agent_settings_tests --test-suite=gpu)
    set_tests_properties(caliper_agent_settings caliper_agent_settings_agent caliper_agent_settings_gpu
        PROPERTIES LABELS "builder;widget" TIMEOUT 0)
    set_tests_properties(caliper_agent_settings_agent PROPERTIES
        SKIP_REGULAR_EXPRESSION "caliper_agent_settings_agent skipped")
    set_tests_properties(caliper_agent_settings_gpu PROPERTIES RESOURCE_LOCK gpu SKIP_RETURN_CODE 77)
    # No test of the settings may reach a model off this machine or touch the
    # system's key store: the switch keeps caliper-agent offline.
    set_tests_properties(caliper_agent_settings caliper_agent_settings_agent caliper_agent_settings_gpu
        PROPERTIES ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1")
    if(TARGET caliper)
        target_sources(caliper_agent_settings_tests PRIVATE ${_settings_dir}/tests/test_agent_settings_app.cpp)
        add_dependencies(caliper_agent_settings_tests caliper)
        add_test(NAME caliper_agent_settings_app COMMAND caliper_agent_settings_tests --test-suite=app)
        set_tests_properties(caliper_agent_settings_app PROPERTIES LABELS "builder;widget;cli" TIMEOUT 0 COST 106
            RESOURCE_LOCK gpu ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>"
            # gpu_skip.h returns 77 only for a device skip with no failures.
            SKIP_RETURN_CODE 77 SKIP_REGULAR_EXPRESSION "caliper_agent_settings_app skipped")
    endif()
endif()
