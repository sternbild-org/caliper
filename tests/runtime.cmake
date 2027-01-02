# The loader and UI fixtures load real instruments. Separate data roots
# keep their state private when CTest runs them together.
add_subdirectory(tests/support/fixtures/throwing)
function(caliper_instrument_fixture target instrument)
    add_dependencies(${target} ${instrument})
    target_compile_definitions(${target} PRIVATE
        CALIPER_TEST_INSTRUMENTS_DIR="${CMAKE_BINARY_DIR}/instruments"
        CALIPER_TEST_FIXTURES_DIR="${CMAKE_BINARY_DIR}/test-instruments"
        CALIPER_TEST_DATA_ROOT="${CMAKE_BINARY_DIR}/test-data/${target}")
endfunction()

caliper_module_tests(renderer SOURCES src/runtime/renderer/tests/test_tensor_extent.cpp
    LIBS caliper_tensor_extent)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend)
    target_sources(caliper_renderer_tests PRIVATE
        src/runtime/renderer/tests/platform/test_window_coverage_linux.cpp
        src/runtime/renderer/tests/platform/test_linux_vulkan.cpp
        src/runtime/renderer/tests/platform/test_vulkan_display_binding_linux.cpp
        src/runtime/renderer/tests/platform/test_vulkan_frame_readback_linux.cpp
        src/runtime/renderer/tests/platform/test_vulkan_frame_submission_linux.cpp
        src/runtime/renderer/tests/platform/test_vulkan_ui_textures_linux.cpp
        src/runtime/renderer/tests/platform/test_vulkan_capture_request_linux.cpp)
    target_link_libraries(caliper_renderer_tests PRIVATE caliper_vulkan_backend imgui glfw)
endif()

caliper_module_tests(instrument_host KEEP_MAC SOURCES
    src/runtime/instrument_host/tests/platform/open_stamp_${_loader_os}.cpp
    src/runtime/instrument_host/tests/test_manifest.cpp
    src/runtime/instrument_host/tests/test_manifest_examples.cpp
    src/runtime/instrument_host/tests/test_negotiation.cpp
    src/runtime/instrument_host/tests/test_watchdog.cpp
    src/runtime/instrument_host/tests/test_loader.cpp
    tests/commands/test_schema_stamp.cpp
    tests/commands/test_blueprint_instrument.cpp tests/commands/test_instrument_acceptance.cpp
    LIBS caliper_host_lib caliper::sdk_testing caliper_test_run_marker)
add_executable(caliper_stamp_writer tests/support/stamp_writer.cpp)
target_link_libraries(caliper_stamp_writer PRIVATE caliper_host_lib caliper_test_run_marker)
target_include_directories(caliper_instrument_host_tests PRIVATE tests)
target_link_libraries(caliper_instrument_host_tests PRIVATE caliper_child_process)
target_compile_definitions(caliper_instrument_host_tests PRIVATE
    CALIPER_STAMP_WRITER="$<TARGET_FILE:caliper_stamp_writer>")
add_dependencies(caliper_instrument_host_tests caliper_stamp_writer)
if(WIN32)
    target_sources(caliper_instrument_host_tests PRIVATE tests/commands/platform/blueprint_links_win.cpp)
else()
    target_sources(caliper_instrument_host_tests PRIVATE tests/commands/platform/blueprint_links_posix.cpp
        src/runtime/instrument_host/tests/platform/test_stamp_publication_posix.cpp)
endif()
caliper_instrument_fixture(caliper_instrument_host_tests hello_world)

# The parent needs a device with surface sharing. On Linux this requires CUDA and Vulkan interop.
if(TARGET caliper_surface AND (APPLE OR CALIPER_TEST_VULKAN_CUDA))
    add_executable(caliper_instrument_start_tests tests/interface/test_instrument_start.cpp)
    target_link_libraries(caliper_instrument_start_tests PRIVATE
        caliper_builder_test_main caliper_surface caliper_test_run_marker)
    caliper_instrument_fixture(caliper_instrument_start_tests hello_world)
    add_dependencies(caliper_instrument_start_tests caliper-instrument-host)

    # The loader starts the host beside its own executable. Only the child gets the failure flag.
    set_target_properties(caliper_instrument_start_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/instrument-start")
    file(GENERATE OUTPUT "$<TARGET_FILE_DIR:caliper_instrument_start_tests>/caliper-instrument-host"
        CONTENT "#!/bin/sh\nCALIPER_TEST_RENDERER_FAIL=1 exec \"$<TARGET_FILE:caliper-instrument-host>\" \"$@\"\n"
        FILE_PERMISSIONS OWNER_READ OWNER_EXECUTE)
    add_test(NAME caliper_instrument_start_tests COMMAND caliper_instrument_start_tests)
    set_tests_properties(caliper_instrument_start_tests PROPERTIES LABELS "gpu;spark" RESOURCE_LOCK gpu
        SKIP_RETURN_CODE 77 TIMEOUT 0
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_BINARY_DIR}/tests/app-data/caliper_instrument_start_tests")
endif()

caliper_module_tests(tensor_bridge SOURCES src/runtime/tensor_bridge/tests/test_tensor_bridge.cpp
    LIBS caliper_tensor_bridge)
caliper_module_tests(live_net_values SOURCES
    ${CALIPER_LIVE_VALUE_SOURCES}
    src/runtime/live/scene_piece_form.cpp
    src/runtime/live/tests/test_live_net_control_decode.cpp
    src/runtime/live/tests/test_live_net_control_exchange.cpp
    src/runtime/live/tests/test_live_net_outbox.cpp
    src/runtime/live/tests/test_live_net_program_mailbox.cpp
    src/runtime/live/tests/test_live_net_publication.cpp
    src/runtime/live/tests/test_live_net_resource_inbox.cpp
    src/runtime/live/tests/test_live_net_scene_inbox.cpp
    src/runtime/live/tests/test_live_net_selection_map.cpp
    src/runtime/live/tests/test_live_net_selection_state.cpp
    src/runtime/live/tests/test_live_net_series_inbox.cpp
    src/runtime/live/tests/test_live_net_snapshot_slots.cpp
    LIBS caliper_net caliper::sdk caliper_device)
caliper_module_tests(live_panels SOURCES
    src/runtime/live/tests/test_live_auto_range.cpp
    src/runtime/live/tests/test_live_views_draw.cpp
    src/runtime/live/tests/test_live_panel_grid.cpp
    src/runtime/live/tests/test_live_panel_chrome.cpp
    src/runtime/live/tests/test_live_plots.cpp
    src/runtime/live/tests/test_live_images.cpp
    src/runtime/live/tests/test_live_scene_panel.cpp
    src/runtime/live/tests/test_live_panel_store.cpp
    src/runtime/live/tests/test_live_points_panel.cpp
    src/runtime/live/tests/test_live_panel_link.cpp
    src/runtime/live/tests/test_live_audio_payload.cpp
    src/runtime/live/tests/test_live_value_payload.cpp
    src/runtime/live/tests/test_live_texture_payload.cpp
    src/runtime/live/tests/test_live_points_payload.cpp
    LIBS libcaliper caliper_test_run_marker)
# Even a CPU snapshot needs the renderer's device kind. No canvas is necessary.
if(TARGET caliper_metal_backend OR TARGET caliper_vulkan_backend)
    target_sources(caliper_live_panels_tests PRIVATE src/runtime/live/tests/test_live_snapshot_check.cpp)
endif()
caliper_module_tests(live_camera SOURCES src/runtime/live/tests/test_camera_press.cpp
    LIBS caliper_scene)
caliper_module_tests(layout KEEP_MAC SOURCES src/runtime/ui/tests/test_dock_layout.cpp
    src/runtime/ui/tests/test_work_area.cpp src/runtime/ui/tests/test_sternbild_fonts.cpp
    src/runtime/ui/tests/test_window_bars.cpp tests/interface/test_ui_recovery.cpp
    LIBS caliper_host_lib caliper::sdk_testing caliper_sternbild_ui nlohmann_json::nlohmann_json
        caliper_test_run_marker)
# The kerning checks need the desktop fonts. A separate output folder keeps
# parallel builds of the app and layout tests from writing the same files.
set_target_properties(caliper_layout_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/layout")
sternbild_tokens_copy_assets(caliper_layout_tests FONTS_DIR "$<TARGET_FILE_DIR:caliper_layout_tests>/assets/fonts")
caliper_instrument_fixture(caliper_layout_tests throwing_instrument)

# The piece command fixture checks the diagnostics of the real Luau
# compiler through the session. The core suite needs no compiler.
if(TARGET caliper_builder_session)
    add_executable(caliper_piece_commands_tests tests/commands/test_piece_commands.cpp
        tests/commands/test_luau_checks.cpp)
    if(UNIX)
        target_sources(caliper_piece_commands_tests PRIVATE tests/commands/platform/test_piece_links_posix.cpp)
    endif()
    target_include_directories(caliper_piece_commands_tests PRIVATE tests)
    target_link_libraries(caliper_piece_commands_tests PRIVATE caliper_builder_test_main
        caliper_builder_session caliper_ui_vm)
    target_compile_definitions(caliper_piece_commands_tests PRIVATE
        CALIPER_TEST_SOURCE_ROOT="${PROJECT_SOURCE_DIR}"
        CALIPER_BUILDER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp-piece-commands")
    add_test(NAME caliper_piece_commands_tests COMMAND caliper_piece_commands_tests)
    # A diagnostic result ends this test, with no CTest deadline.
    set_tests_properties(caliper_piece_commands_tests PROPERTIES TIMEOUT 0)
    caliper_headless_test(caliper_piece_commands_tests)
endif()

if(TARGET caliper_blueprint_runtime)
    caliper_module_tests(live_components SOURCES
        src/runtime/live/tests/test_live_panel_gesture.cpp
        src/runtime/live/tests/test_live_panel_events.cpp
        src/runtime/live/tests/test_live_point_selection.cpp
        src/runtime/live/tests/test_live_points_box.cpp
        src/runtime/live/tests/test_live_point_pick.cpp
        src/runtime/live/tests/test_source_texture_cache.cpp
        src/runtime/live/tests/test_ui_scene_host.cpp
        src/runtime/live/tests/test_scene_source_snapshot.cpp
        src/runtime/live/tests/test_viewport_picks.cpp
        src/runtime/live/tests/test_staged_marks.cpp
        src/runtime/live/tests/test_viewport_key_masks.cpp
        src/runtime/live/tests/test_viewport_projection.cpp
        src/runtime/live/tests/test_viewport_overlays.cpp
        src/runtime/live/tests/test_scene_digest.cpp
        src/runtime/live/tests/test_scene_source_columns.cpp
        LIBS caliper_blueprint_runtime)
endif()

# The state of a load. One case reads the attachment, which needs the whole runtime library.
if(TARGET caliper_blueprint_runtime)
    add_executable(caliper_loading_tests src/runtime/loading/tests/test_loading.cpp
        src/runtime/loading/workspace_loading.cpp)
    target_link_libraries(caliper_loading_tests PRIVATE caliper_builder_test_main caliper_blueprint_runtime)
    set_target_properties(caliper_loading_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_loading_tests COMMAND caliper_loading_tests)
    set_tests_properties(caliper_loading_tests PROPERTIES LABELS module TIMEOUT 0
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_loading_tests")
    caliper_headless_test(caliper_loading_tests)
endif()

# ProgramSync is inline. The wire fixtures need the header and the codec,
# but no graphics backend or session.
caliper_module_tests(live_wire KEEP_MAC SOURCES tests/commands/test_net_wire_32.cpp LIBS caliper_net caliper::sdk)
# These peer tests use the POSIX live source.
if(NOT WIN32)
    target_sources(caliper_live_wire_tests PRIVATE tests/commands/platform/test_live_wire_posix.cpp)
endif()

# The programs of all shown instruments. A session, the program host of the
# app and a link in place of the script need no graphics backend.
if(TARGET caliper_builder_session)
    caliper_module_tests(shown_programs SOURCES tests/commands/test_shown_programs.cpp
        LIBS caliper_builder_session caliper_net caliper::sdk)
    target_include_directories(caliper_shown_programs_tests PRIVATE tests)
    target_compile_definitions(caliper_shown_programs_tests PRIVATE
        CALIPER_BUILDER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp-shown-programs")
endif()
