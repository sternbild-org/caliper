# The session module (design/builder-session.md):
#   caliper_builder_session        Session, which binds the blueprint, catalog,
#                                  commands and loaders libraries for one
#                                  workspace, with the blueprint edits, the line
#                                  diff, the loader catalog provider, the
#                                  resolved data of a panel and the widget
#                                  agent's context bundle
#   caliper_builder_session_host   the strict loopback HTTP server of the
#                                  command endpoints (POSIX; a stub on Windows)
#   caliper-builder-host           a test tool that stands in for the app's
#                                  command endpoints
if(NOT TARGET caliper_builder_loaders)
    message(STATUS "caliper_builder: the session module needs the loaders module and is skipped")
    return()
endif()
find_package(Threads REQUIRED)

if(NOT TARGET caliper_workspace_files)
    include(../workspace/target.cmake)
endif()

add_library(caliper_builder_session STATIC
    ${CALIPER_PAGE_STATE}
    approval_card.cpp
    instrument_files.cpp
    session_instrument_files.cpp
    context_bundle.cpp
    control_edit.cpp
    event_ring.cpp
    command_jobs.cpp
    intervene_commands.cpp
    line_diff.cpp
    loader_catalog.cpp
    panel_data.cpp
    panel_data_viewer.cpp
    session_page_snapshot.cpp
    stroke_commands.cpp
    program_commands.cpp
    piece_commands.cpp
    piece_usage.cpp
    ui_lint.cpp
    resource_commands.cpp
    program_edit.cpp
    resolve.cpp
    run_commands.cpp
    chat_commands.cpp
    runner_commands.cpp
    session.cpp
    session_state.cpp
    session_state_files.cpp
    session_undo.cpp
    session_catalog.cpp
    session_blueprint.cpp
    session_preview.cpp
    session_permissions.cpp
    blueprint_edit.cpp
    util.cpp
    interactive_commands.cpp
    state_commands.cpp
    selection_commands.cpp
    cursor_commands.cpp
    entity_commands.cpp
    camera_commands.cpp
    annotation_commands.cpp
    references.cpp
    steps_window.cpp
    operator_steps.cpp
    panel_data_scene.cpp)
target_include_directories(caliper_builder_session
    PUBLIC "${CALIPER_BUILDER_INCLUDE_ROOT}"
    PRIVATE "${_caliper_repo_root}/src")
target_link_libraries(caliper_builder_session
    PUBLIC caliper_builder_blueprint caliper_programs caliper_builder_catalog caliper_builder_commands
           caliper_builder_loaders caliper_builder_operators caliper_builder_text nlohmann_json::nlohmann_json
    PRIVATE caliper_system caliper_workspace_files Threads::Threads tomlplusplus::tomlplusplus)
target_compile_features(caliper_builder_session PUBLIC cxx_std_17)
include(../platform/time.cmake)
target_link_libraries(caliper_builder_session PRIVATE caliper_time)
if(WIN32)
    set(_session_api win)
    target_compile_definitions(caliper_builder_session PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    set(_session_api posix)
    # A checkpoint flush includes device caches on the Mac.
    if(APPLE)
        target_sources(caliper_builder_session PRIVATE platform/flush_mac.cpp)
    else()
        target_sources(caliper_builder_session PRIVATE platform/flush_linux.cpp)
    endif()
endif()
target_sources(caliper_builder_session PRIVATE
    platform/checkpoint_${_session_api}.cpp platform/identity_${_session_api}.cpp)
if(NOT MSVC)
    target_compile_options(caliper_builder_session PRIVATE -Wall -Wextra)
endif()
# The widget agent's scope rule, which caliper-agent reads at start, embedded
# in the context bundle (context_bundle.cpp) so that both apply one rule.
set(_widget_scopes "${CMAKE_CURRENT_SOURCE_DIR}/../commands/inline_chat_scopes.json")
file(READ "${_widget_scopes}" CALIPER_WIDGET_SCOPES_JSON)
configure_file(context_bundle_scopes.h.in
    "${CMAKE_CURRENT_BINARY_DIR}/generated/caliper_builder/widget_scopes_json.h" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_widget_scopes}")
target_include_directories(caliper_builder_session PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

add_library(caliper_builder_session_host STATIC command_server.cpp platform/command_server_${_session_api}.cpp)
target_link_libraries(caliper_builder_session_host PUBLIC caliper_builder_session Threads::Threads)
if(NOT MSVC)
    target_compile_options(caliper_builder_session_host PRIVATE -Wall -Wextra)
endif()

if(BUILD_TESTS)
    # The tests start this host in place of the app's command endpoints.
    add_executable(caliper-builder-host "${_caliper_repo_root}/tests/support/builder/platform/builder_host_${_session_api}.cpp")
    target_link_libraries(caliper-builder-host PRIVATE caliper_builder_session_host)
    target_include_directories(caliper-builder-host PRIVATE "${_caliper_repo_root}/tests")
endif()

caliper_builder_add_tests(session KEEP_MAC
    SOURCES
        tests/test_control_edit.cpp
        tests/test_events.cpp
        tests/test_run_commands.cpp
        tests/test_runner_commands.cpp
        tests/test_program_commands.cpp
        tests/test_program_pick.cpp
        tests/test_resource_commands.cpp
        tests/test_intervene_commands.cpp
        tests/test_line_diff.cpp
        tests/test_table_conformance.cpp
        tests/test_blueprint_edit.cpp
        tests/test_session.cpp
        tests/test_loader_redo.cpp
        tests/test_preview.cpp
        tests/test_context_bundle.cpp
        tests/test_review.cpp
        tests/test_content_review.cpp
        tests/test_history_refusal.cpp
        tests/test_resolve.cpp
        tests/test_panel_data.cpp
        tests/test_panel_data_viewer.cpp
        tests/test_panel_snapshot.cpp
        tests/test_page_snapshot.cpp
        tests/test_browser_windows.cpp
        tests/test_shown_panel.cpp
        tests/test_served_sources.cpp
        tests/test_acceptance.cpp
        tests/test_agent_modes.cpp
        tests/test_interactive_commands.cpp
        tests/test_entity_commands.cpp
        tests/test_references.cpp
        tests/test_state.cpp
        tests/test_instrument_state.cpp
        tests/test_instrument_guide_save.cpp
        tests/test_step_history.cpp
        tests/test_cursor.cpp
        tests/test_annotation_commands.cpp
    LIBS caliper_builder_session_host caliper_subprocess caliper_builder_duckdb tomlplusplus::tomlplusplus)
if(TARGET caliper_builder_session_tests)
    # The editor tests compare the command error with each writer of the library.
    if(TARGET caliper::wgsl)
        target_sources(caliper_builder_session_tests PRIVATE tests/test_program_writers.cpp)
        target_link_libraries(caliper_builder_session_tests PRIVATE caliper::wgsl)
    endif()
    target_sources(caliper_builder_session_tests PRIVATE tests/platform/permissions_${_session_api}.cpp)
    # Only the Mac can interrupt the actual move with the immutable flag.
    if(APPLE)
        target_sources(caliper_builder_session_tests PRIVATE tests/platform/rename_mac.cpp)
    else()
        target_sources(caliper_builder_session_tests PRIVATE tests/platform/rename_portable.cpp)
    endif()
    if(UNIX)
        # These cases require loopback sockets, POSIX file modes or symbolic links.
        target_sources(caliper_builder_session_tests PRIVATE
            tests/platform/test_acceptance_posix.cpp tests/platform/test_agent_modes_posix.cpp
            tests/platform/test_checkpoint_publication_posix.cpp
            tests/platform/test_context_bundle_posix.cpp tests/platform/test_history_refusal_posix.cpp
            tests/platform/test_intervene_commands_posix.cpp tests/platform/test_preview_posix.cpp
            tests/platform/test_review_posix.cpp tests/platform/test_runner_commands_posix.cpp
            tests/platform/test_session_posix.cpp)
    endif()
    target_include_directories(caliper_builder_session_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests/support")
    target_compile_definitions(caliper-builder-host PRIVATE CALIPER_TEST_CHECKPOINT)
    set_tests_properties(builder_session PROPERTIES COST 25)
    # The HTTP acceptance test runs the stand-in host as a child process.
    add_dependencies(caliper_builder_session_tests caliper-builder-host)
    # CALIPER_BUILDER_TEST_PYTHON (the loaders module's cache variable) names an
    # interpreter with numpy; when it is empty, the test that runs a Python
    # loader's script says it is skipped and checks only the approval.
    target_compile_definitions(caliper_builder_session_tests PRIVATE
        CALIPER_BUILDER_HOST_EXE="$<TARGET_FILE:caliper-builder-host>"
        CALIPER_BUILDER_TEST_PYTHON="${CALIPER_BUILDER_TEST_PYTHON}")
endif()
# The stop test of the stand-in host is in the subprocess suite, because the hosted linux job runs that suite and does
# not build the session suite.
if(BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(caliper_builder_subprocess_tests PRIVATE tests/platform/test_stand_in_stop_linux.cpp)
    add_dependencies(caliper_builder_subprocess_tests caliper-builder-host)
    target_compile_definitions(caliper_builder_subprocess_tests PRIVATE
        CALIPER_BUILDER_HOST_EXE="$<TARGET_FILE:caliper-builder-host>")
endif()
