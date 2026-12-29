# Reference suites have a separate entry for their refusal and format checks, without the label long.
function(caliper_match_behavior name)
    add_test(NAME ${name}_behavior COMMAND ${name}_tests --test-suite=behavior)
    foreach(prop LABELS ENVIRONMENT SKIP_RETURN_CODE RESOURCE_LOCK TIMEOUT)
        get_test_property(${name} ${prop} value)
        if(NOT value STREQUAL "NOTFOUND")
            if(prop STREQUAL "LABELS")
                list(REMOVE_ITEM value long)
            endif()
            set_tests_properties(${name}_behavior PROPERTIES ${prop} "${value}")
        endif()
    endforeach()
endfunction()

# A comparison of library pieces on the device of the pictures. SOURCES are relative to the calling folder.
# REFERENCES names the folder of its saved images. BEHAVIOR gives the cases of the suite "behavior" an entry of
# their own. SCENE_VIEW compiles the scene view in, as libcaliper compiles it.
function(caliper_match_suite name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "BEHAVIOR;REFERENCES;SCENE_VIEW" "" "SOURCES;LIBRARIES")
    set(_libraries caliper_draw caliper_draw_host caliper_scene caliper_net ${arg_LIBRARIES})
    foreach(_target caliper_picture_device ${_libraries})
        if(NOT TARGET ${_target})
            return()
        endif()
    endforeach()
    set(_test caliper_${name}_match)
    if(arg_SCENE_VIEW)
        list(APPEND arg_SOURCES ${CALIPER_SCENE_VIEW_SOURCES})
    endif()
    add_executable(${_test}_tests ${arg_SOURCES})
    target_include_directories(${_test}_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/stb" "${CMAKE_SOURCE_DIR}/tests")
    target_link_libraries(${_test}_tests PRIVATE ${_libraries} caliper_tensor_bridge caliper::sdk
        caliper_picture_device caliper_test_support)
    set_target_properties(${_test}_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    set(_labels gfx ${name}_match long)
    if(NOT APPLE)
        list(APPEND _labels spark)
    endif()
    set(_cases)
    if(arg_BEHAVIOR)
        set(_cases --test-suite-exclude=behavior)
    endif()
    add_test(NAME ${_test} COMMAND ${_test}_tests ${_cases})
    set_tests_properties(${_test} PROPERTIES LABELS "${_labels}" SKIP_RETURN_CODE 77 TIMEOUT 0 RESOURCE_LOCK gpu)
    if(arg_REFERENCES)
        # The original renderer supplied these fixed reference images.
        target_compile_definitions(${_test}_tests PRIVATE CALIPER_MATCH_SUITE="${name}")
        set_tests_properties(${_test} PROPERTIES ENVIRONMENT
            "CALIPER_MATCH_REFERENCES=${CMAKE_SOURCE_DIR}/tests/support/match_references")
    endif()
    if(arg_BEHAVIOR)
        caliper_match_behavior(${_test})
    endif()
endfunction()

# doctest is declared and fetched in cmake/Dependencies.cmake.
caliper_fetch_doctest()

# The device of the pictures (tests/support/gfx/picture_device.h). It exists where the draw side has a graphics
# backend and the producer runtime has a compute device: Metal on macOS, and Vulkan with CUDA on Linux.
if(TARGET caliper_producer AND APPLE)
    add_library(caliper_picture_device STATIC support/gfx/platform/picture_device_mac.mm
        support/gfx/platform/picture_batch_mac.mm)
    target_compile_options(caliper_picture_device PRIVATE -fobjc-arc)
    set_target_properties(caliper_picture_device PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(caliper_picture_device PRIVATE
        "-framework Metal" "-framework MetalPerformanceShaders" "-framework Foundation")
elseif(TARGET caliper_producer AND CALIPER_TEST_VULKAN_CUDA AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(caliper_picture_device STATIC support/gfx/platform/picture_device_linux.cpp
        support/gfx/platform/picture_batch_linux.cpp)
    target_link_libraries(caliper_picture_device PRIVATE volk::volk)
    if(TARGET caliper_programs)
        target_compile_definitions(caliper_picture_device PRIVATE CALIPER_PRODUCER_HAVE_SANDBOX=1)
    endif()
endif()
if(TARGET caliper_picture_device)
    target_include_directories(caliper_picture_device PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(caliper_picture_device PRIVATE cxx_std_17)
    target_link_libraries(caliper_picture_device PUBLIC caliper_producer caliper_gfx caliper_device caliper_test_support)
endif()

# Windows has no rpath: a test binary that links libtorch (or dlopens a torch
# instrument) finds c10.dll / torch_cpu.dll only beside itself or on PATH. Without
# them it dies 0xc0000135 before main, and on a desktop session (a CI runner
# included) the loader's "DLL was not found" dialog holds the process open.
# One copy into the tests' output dir serves every torch-linked
# test binary (and the torch instruments the embed tests load),
# mirroring the caliper exe's "Copying PyTorch DLLs" step in the root CMakeLists.
if(CALIPER_WITH_TORCH AND MSVC)
    file(GLOB _caliper_test_torch_dlls "${LIBTORCH_DIR}/lib/*.dll")
    set(_caliper_test_torch_dlls_stamp "${CMAKE_CURRENT_BINARY_DIR}/torch_dlls.stamp")
    add_custom_command(OUTPUT "${_caliper_test_torch_dlls_stamp}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${_caliper_test_torch_dlls} "${CMAKE_CURRENT_BINARY_DIR}"
        COMMAND ${CMAKE_COMMAND} -E touch "${_caliper_test_torch_dlls_stamp}"
        DEPENDS ${_caliper_test_torch_dlls}
        COMMENT "Copying PyTorch DLLs next to the test executables")
    add_custom_target(caliper_test_torch_dlls DEPENDS "${_caliper_test_torch_dlls_stamp}")
endif()
# Each test target that links libtorch or dlopens a torch instrument calls this,
# so the DLLs land before it runs.
function(caliper_test_needs_torch_dlls target)
    if(TARGET caliper_test_torch_dlls)
        add_dependencies(${target} caliper_test_torch_dlls)
    endif()
endfunction()

# The app and the shot command share the signal handler and its frame request.
caliper_module_tests(shell SOURCES ../src/app/shell/tests/test_stop_request.cpp
    ../src/app/shell/stop_request.cpp LIBS caliper_app_paths caliper_signal_handler)
if(WIN32)
    target_sources(caliper_shell_tests PRIVATE ../src/app/shell/tests/platform/installed_handler_win.cpp)
else()
    target_sources(caliper_shell_tests PRIVATE ../src/app/shell/tests/platform/installed_handler_posix.cpp)
endif()

# The instrument startup test restores a UI checkpoint after a fault.
caliper_module_tests(crash_guard KEEP_MAC SOURCES commands/test_crash_guard.cpp
    LIBS caliper_process_start caliper_child_process caliper::ui_stack caliper::sdk_testing caliper_test_run_marker)
if(WIN32)
    target_sources(caliper_crash_guard_tests PRIVATE commands/platform/test_guard_win.cpp)
else()
    target_sources(caliper_crash_guard_tests PRIVATE commands/platform/test_guard_posix.cpp)
    # The host process that ends with a fault, for two cases.
    add_executable(caliper_guard_child commands/platform/guard_child_posix.cpp)
    target_link_libraries(caliper_guard_child PRIVATE caliper_jobs caliper_crash_guard)
    add_dependencies(caliper_crash_guard_tests caliper_guard_child)
    target_compile_definitions(caliper_crash_guard_tests PRIVATE CALIPER_GUARD_CHILD="$<TARGET_FILE:caliper_guard_child>")
endif()
caliper_instrument_fixture(caliper_crash_guard_tests throwing_instrument)
if(TARGET rebuilt_throwing_instrument)
    add_dependencies(caliper_crash_guard_tests rebuilt_throwing_instrument)
endif()

caliper_module_tests(audio_wire KEEP_MAC SOURCES commands/test_audio_wire.cpp
    LIBS caliper_api caliper::sdk)
if(UNIX)
    target_sources(caliper_audio_wire_tests PRIVATE commands/platform/test_audio_socket_posix.cpp)
endif()
# The shared memory cases use POSIX file descriptors and the live client.
if(TARGET caliper_live_posix)
    target_link_libraries(caliper_audio_wire_tests PRIVATE caliper_live_posix)
    caliper_module_gpu_cases(caliper_audio_wire_tests)
    target_sources(caliper_audio_wire_tests PRIVATE commands/platform/test_audio_shm_posix.cpp)
    if(APPLE)
        target_sources(caliper_audio_wire_tests PRIVATE commands/platform/audio_shm_mac.cpp)
    else()
        target_sources(caliper_audio_wire_tests PRIVATE commands/platform/audio_shm_linux.cpp)
    endif()
endif()

# The service needs its stores but no renderer. A symbolic link loop
# gives a repeatable file status error on POSIX.
if(UNIX)
    caliper_module_tests(artifact_service KEEP_MAC SOURCES commands/platform/test_artifact_service_posix.cpp
        LIBS libcaliper caliper::sdk caliper_test_run_marker)
    target_include_directories(caliper_artifact_service_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# The socket fixtures use POSIX signals and local server ports. Run one
# server at a time to keep its backpressure and disconnect events isolated.
set_tests_properties(caliper_audio_wire_tests PROPERTIES RUN_SERIAL TRUE)
if(NOT WIN32)
    caliper_module_tests(hub KEEP_MAC SOURCES commands/platform/test_hub_posix.cpp LIBS caliper_api caliper::sdk)
    if(APPLE)
        target_sources(caliper_hub_tests PRIVATE commands/platform/hub_memory_mac.cpp)
    else()
        target_sources(caliper_hub_tests PRIVATE commands/platform/hub_memory_linux.cpp)
    endif()
    caliper_module_tests(api KEEP_MAC SOURCES ../src/app/api/tests/platform/test_api_posix.cpp LIBS caliper_api caliper::sdk)
    if(APPLE)
        target_sources(caliper_api_tests PRIVATE ../src/app/api/tests/platform/fixtures_mac.cpp)
    else()
        target_sources(caliper_api_tests PRIVATE ../src/app/api/tests/platform/fixtures_linux.cpp)
    endif()
    target_include_directories(caliper_api_tests PRIVATE ${THIRD_PARTY_DIR}/stb)
    target_compile_definitions(caliper_api_tests PRIVATE CALIPER_TEST_THROWING_LIBRARY="$<TARGET_FILE_NAME:rebuilt_throwing_instrument>")
    add_dependencies(caliper_api_tests rebuilt_throwing_instrument)
    set_tests_properties(caliper_api_tests caliper_hub_tests PROPERTIES RUN_SERIAL TRUE)
    caliper_long_cases(caliper_hub_tests)
    # The process tests start the app with the example instruments.
    caliper_instrument_fixture(caliper_api_tests hello_world)
    if(CALIPER_WITH_TORCH)
        add_dependencies(caliper_api_tests mnist)
    else()
        target_compile_definitions(caliper_api_tests PRIVATE CALIPER_TESTS_NO_TORCH_INSTRUMENTS=1)
    endif()
    if(NOT CALIPER_WITH_BUILDER)
        # The app that the process cases of Caliper API start has no command layer in this build.
        target_compile_definitions(caliper_api_tests PRIVATE CALIPER_TESTS_NO_BUILDER=1)
    endif()
endif()

# Caliper API's command endpoints over a real builder session
# (src/app/api/session_gateway.h): the server in this process with a session
# over a temporary workspace and a fake frame thread, driven over HTTP, and the
# built caliper-mcp as a child against it. caliper_api_session and the builder
# targets are defined after this folder (CMakeLists.txt, CALIPER_WITH_BUILDER).
if(CALIPER_WITH_BUILDER AND NOT WIN32)
    add_executable(caliper_api_commands_tests support/test_main.cpp commands/test_api_commands.cpp ../src/app/api/tests/test_snapshot_encoder.cpp)
    target_link_libraries(caliper_api_commands_tests PRIVATE caliper_test_support caliper_api_session caliper_ui_vm
        caliper_subprocess caliper_builder_duckdb caliper_test_run_marker)
    target_include_directories(caliper_api_commands_tests PRIVATE ${CMAKE_SOURCE_DIR}/src/agent/mcp/tests)
    set_target_properties(caliper_api_commands_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_api_commands_tests caliper-mcp)
    target_compile_definitions(caliper_api_commands_tests PRIVATE CALIPER_MCP_EXE="$<TARGET_FILE:caliper-mcp>")
    add_test(NAME caliper_api_commands COMMAND caliper_api_commands_tests)
    caliper_headless_test(caliper_api_commands_tests TESTS caliper_api_commands)
    set_tests_properties(caliper_api_commands PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_api_commands")
endif()
# The manifest parser and the loader compiled as a build without
# CALIPER_WITH_BUILDER compiles them, without CALIPER_HOST_BLUEPRINT_RUNTIME and
# with no builder library, so that the path that lists every kind = "blueprint"
# instrument as refused runs in every build without a second full build.
add_executable(caliper_loader_noblueprint_tests support/test_main.cpp ../src/runtime/instrument_host/tests/test_blueprint_instrument_noblueprint.cpp
    ${CALIPER_LOADER_SOURCES}
)
caliper_loader_settings(caliper_loader_noblueprint_tests)
target_include_directories(caliper_loader_noblueprint_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_loader_noblueprint_tests PRIVATE caliper_test_support caliper::sdk caliper_workspace_files caliper_jobs
    tomlplusplus::tomlplusplus)
if(UNIX)
    target_link_libraries(caliper_loader_noblueprint_tests PRIVATE ${CMAKE_DL_LIBS})
endif()
set_target_properties(caliper_loader_noblueprint_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_loader_noblueprint COMMAND caliper_loader_noblueprint_tests)
caliper_headless_test(caliper_loader_noblueprint_tests TESTS caliper_loader_noblueprint)
set_tests_properties(caliper_loader_noblueprint PROPERTIES TIMEOUT 0)
# Job publications cross the host and the command layer. A headless session
# can prove them without an app, a network listener or a graphics backend.
if(CALIPER_WITH_BUILDER)
    add_executable(caliper_job_events_tests commands/test_job_events.cpp commands/test_command_claims.cpp)
    target_include_directories(caliper_job_events_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(caliper_job_events_tests PRIVATE caliper_builder_test_main caliper_jobs
        caliper_builder_session caliper_net caliper_test_run_marker)
    target_compile_definitions(caliper_job_events_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_BUILDER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp-job-events")
    add_test(NAME caliper_job_events COMMAND caliper_job_events_tests)
    caliper_headless_test(caliper_job_events_tests TESTS caliper_job_events)
    # A test waits for the publication itself. Its workspace and data stay private.
    set_tests_properties(caliper_job_events PROPERTIES TIMEOUT 0 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_job_events")
endif()
# The run bar commands need the session and the hub, with no window or renderer.
if(CALIPER_WITH_BUILDER AND NOT WIN32)
    add_executable(caliper_run_controls_tests commands/test_run_controls.cpp)
    target_include_directories(caliper_run_controls_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(caliper_run_controls_tests PRIVATE caliper_builder_test_main
        caliper_builder_session caliper_net caliper_test_run_marker)
    target_compile_definitions(caliper_run_controls_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_BUILDER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp-run-controls")
    add_test(NAME caliper_run_controls COMMAND caliper_run_controls_tests)
    set_tests_properties(caliper_run_controls PROPERTIES TIMEOUT 0 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_run_controls")
    caliper_headless_test(caliper_run_controls_tests TESTS caliper_run_controls)
endif()
# What instrument.save writes is what the loader accepts: a builder session saves
# an instrument and the loader lists and validates it (commands/test_blueprint_instrument_session.cpp).
if(CALIPER_WITH_BUILDER AND NOT WIN32)
    add_executable(caliper_blueprint_instrument_session_tests support/test_main.cpp commands/test_blueprint_instrument_session.cpp)
    target_compile_definitions(caliper_blueprint_instrument_session_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(caliper_blueprint_instrument_session_tests PRIVATE caliper_demo_workspace caliper_test_support caliper_host_lib caliper_net
        caliper_builder_session caliper_builder_duckdb caliper_test_run_marker)
    set_target_properties(caliper_blueprint_instrument_session_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_blueprint_instrument_session COMMAND caliper_blueprint_instrument_session_tests)
    caliper_headless_test(caliper_blueprint_instrument_session_tests TESTS caliper_blueprint_instrument_session)
    set_tests_properties(caliper_blueprint_instrument_session PROPERTIES TIMEOUT 0)
    # A second process holds a file lock while a headless session needs it (commands/platform/test_held_locks_posix.cpp).
    add_executable(caliper_lock_holder support/builder/lock_holder.cpp)
    target_link_libraries(caliper_lock_holder PRIVATE caliper_builder_commands caliper_host_lib caliper_workspace_files
        tomlplusplus::tomlplusplus)
    add_executable(caliper_held_locks_tests commands/platform/test_held_locks_posix.cpp)
    target_include_directories(caliper_held_locks_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(caliper_held_locks_tests PRIVATE caliper_builder_test_main caliper_host_lib caliper_builder_session
        caliper_ui_vm caliper_test_run_marker)
    add_dependencies(caliper_held_locks_tests caliper_lock_holder)
    target_compile_definitions(caliper_held_locks_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_BUILDER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp-held-locks"
        CALIPER_LOCK_HOLDER_EXE="$<TARGET_FILE:caliper_lock_holder>")
    add_test(NAME caliper_held_locks COMMAND caliper_held_locks_tests)
    set_tests_properties(caliper_held_locks PROPERTIES TIMEOUT 0 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_held_locks")
    caliper_headless_test(caliper_held_locks_tests TESTS caliper_held_locks)
endif()

# Desktop miniaudio playback engine tests (headless under CALIPER_AUDIO_BACKEND=null).
if(TARGET caliper_audio_engine)
    add_executable(test_audio_engine support/test_main.cpp ../src/runtime/audio/tests/test_audio_engine.cpp)
    target_include_directories(test_audio_engine PRIVATE ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(test_audio_engine PRIVATE caliper_audio_engine caliper_system caliper_test_support)
    set_target_properties(test_audio_engine PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME test_audio_engine COMMAND test_audio_engine)
    set_tests_properties(test_audio_engine PROPERTIES LABELS "audio" RUN_SERIAL TRUE TIMEOUT 0)
    caliper_headless_test(test_audio_engine)
endif()

# The scene tests validate the fixture draw lists on the recording backend without a GPU.
add_executable(caliper_scene_tests
    ../src/runtime/scene/tests/scene_main.cpp
    ../src/runtime/scene/tests/test_scene_store.cpp
    ../src/runtime/scene/tests/test_scene_matrices.cpp
    ../src/runtime/scene/tests/test_scene_cameras.cpp
    ../src/runtime/scene/tests/test_scene_pick.cpp
    ../src/runtime/scene/tests/test_scene_scale_bar.cpp
    ../src/runtime/scene/tests/test_scene_surface.cpp
)
target_link_libraries(caliper_scene_tests PRIVATE caliper_test_support caliper_scene)
set_target_properties(caliper_scene_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_scene_tests COMMAND caliper_scene_tests)
set_tests_properties(caliper_scene_tests PROPERTIES TIMEOUT 0)
caliper_headless_test(caliper_scene_tests)

# The Luau VM and panel host run headless even without the builder.
add_executable(caliper_ui_tests
    support/test_main.cpp
    ../src/runtime/interface_engine/tests/test_interface_engine.cpp
    ../src/runtime/interface_engine/tests/test_ui_examples.cpp
    ../src/runtime/interface_engine/tests/test_ui_piece_check.cpp
    ../src/runtime/interface_engine/tests/test_ui_colormap.cpp
    ../src/runtime/interface_engine/tests/test_ui_backend.cpp
    ../src/runtime/interface_engine/tests/test_ui_raw_source.cpp
    ../src/runtime/interface_engine/tests/test_ui_source_table.cpp
    ../src/runtime/interface_engine/tests/test_ui_vm_args.cpp
    ../src/runtime/interface_engine/tests/test_ui_theme_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_canvas_path.cpp
    ../src/runtime/interface_engine/tests/test_ui_draw_scope.cpp
    ../src/runtime/interface_engine/tests/test_ui_plot_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_scene_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_layout_scope.cpp
    ../src/runtime/interface_engine/tests/test_ui_widgets_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_canvas_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_pick_value.cpp
    ../src/runtime/interface_engine/tests/test_ui_number_format.cpp
    ../src/runtime/interface_engine/tests/test_ui_image_raster.cpp
    ../src/runtime/interface_engine/tests/test_ui_params_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_cursor_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_frame_guard.cpp
    ../src/runtime/interface_engine/tests/test_ui_luau_value.cpp
    ../src/runtime/interface_engine/tests/test_ui_state_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_sources_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_picks_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_cmd_library.cpp
    ../src/runtime/interface_engine/tests/test_ui_vm.cpp
    ../src/runtime/interface_engine/tests/test_ui_pick_writes.cpp
    ../src/runtime/interface_engine/tests/test_ui_audio.cpp
    ../src/runtime/interface_engine/tests/test_ui_limits_recovery.cpp
    ../src/runtime/interface_engine/tests/test_ui_display_frame_budget.cpp
    ../src/runtime/interface_engine/tests/test_ui_anim.cpp
    ../src/runtime/interface_engine/tests/test_ui_area.cpp
    ../src/runtime/interface_engine/tests/test_ui_private_context.cpp
    ../src/runtime/interface_engine/tests/test_ui_source_views.cpp
    ../src/runtime/interface_engine/tests/test_ui_unified_draw.cpp
    ../src/runtime/interface_engine/tests/test_ui_gestures.cpp
    ../src/runtime/interface_engine/tests/test_ui_furniture.cpp
    ../src/runtime/interface_engine/tests/test_ui_host_modules.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_look.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_pointer.cpp
    ../src/runtime/interface_engine/tests/test_ui_piece_context_scope.cpp
    ../src/runtime/interface_engine/tests/test_ui_panel_loading.cpp
    ../src/runtime/interface_engine/tests/test_ui_piece_frame.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_key_marks.cpp
    ../src/runtime/interface_engine/tests/test_ui_text_layout.cpp
    ../src/runtime/interface_engine/tests/test_ui_piece_body.cpp
    ../src/runtime/interface_engine/tests/test_ui_image_texture_pool.cpp
    ../src/runtime/interface_engine/tests/test_ui_browser_panel_control.cpp
    ../src/runtime/interface_engine/tests/test_ui_panel_status.cpp
    ../src/runtime/interface_engine/tests/test_ui_source_image_rgba.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_controls.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_images.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_table.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_area.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_sliders.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_field_row.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_flow.cpp
    ../src/runtime/interface_engine/tests/test_ui_text_regions.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_canvas.cpp
    ../src/runtime/interface_engine/tests/test_ui_draw_surface.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_plot.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_scene.cpp
    ../src/runtime/interface_engine/tests/test_ui_imgui_plot3d.cpp
    ../src/runtime/interface_engine/tests/test_ui_theme_values.cpp
    ../src/runtime/interface_engine/tests/test_ui_point_source.cpp
    ../src/runtime/interface_engine/tests/test_ui_linked_picks.cpp
    interface/interface_engine/test_probe_scan.cpp
    interface/interface_engine/test_spatial_robustness.cpp
    interface/interface_engine/test_robustness_chart.cpp)
# The host diagnostic crosses the boundary from the manifest to the compiler.
if(TARGET caliper_programs)
    target_link_libraries(caliper_ui_tests PRIVATE caliper_programs)
    target_sources(caliper_ui_tests PRIVATE ../src/runtime/interface_engine/tests/test_manifest_diagnostic.cpp)
endif()
target_compile_definitions(caliper_ui_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(caliper_ui_tests PRIVATE caliper_ui_imgui caliper_sternbild_ui Luau.VM caliper_test_support
    tomlplusplus::tomlplusplus)
set_target_properties(caliper_ui_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
sternbild_tokens_copy_assets(caliper_ui_tests FONTS_DIR "$<TARGET_FILE_DIR:caliper_ui_tests>/assets/fonts")
add_test(NAME caliper_ui_tests COMMAND caliper_ui_tests --test-suite-exclude=long)
set_tests_properties(caliper_ui_tests PROPERTIES LABELS "ui;ui_parity" TIMEOUT 0 RUN_SERIAL TRUE)
add_test(NAME test_ui_audio COMMAND caliper_ui_tests --test-suite=ui_audio)
set_tests_properties(test_ui_audio PROPERTIES LABELS "ui;audio" TIMEOUT 0 RUN_SERIAL TRUE)
caliper_headless_test(caliper_ui_tests TESTS caliper_ui_tests test_ui_audio)

# The browser draws a panel in slices on the display thread. This program links that worker selection
# and its own frame clock, thus a case can suspend a script at a selected frame.
caliper_module_tests(ui_sliced SOURCES
    ../src/runtime/interface_engine/platform/worker_web.cpp
    ../src/runtime/interface_engine/tests/test_ui_sliced.cpp
    LIBS caliper_ui_imgui)

# 2,000-frame soak test across all MNIST exemplar UI pieces: verifies zero refusals
# and flat post-GC Luau VM heap after warmup.
add_executable(caliper_ui_soak_tests support/test_main.cpp ../src/runtime/interface_engine/tests/test_ui_soak.cpp)
target_link_libraries(caliper_ui_soak_tests PRIVATE caliper_ui_imgui caliper_sternbild_ui caliper_test_support)
target_compile_definitions(caliper_ui_soak_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
set_target_properties(caliper_ui_soak_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_ui_soak_tests COMMAND caliper_ui_soak_tests --test-suite-exclude=long)
set_tests_properties(caliper_ui_soak_tests PROPERTIES LABELS "ui;soak" TIMEOUT 0)

# Standalone C++17 tests of the 2-D vector surface (src/runtime/interface_engine/ui_vector.h) and its components:
# headless, no GPU, runs on macOS and Windows even when CALIPER_WITH_BUILDER=OFF.
add_executable(caliper_ui_vector_tests support/test_main.cpp
    ../src/runtime/interface_engine/tests/test_ui_affine.cpp
    ../src/runtime/interface_engine/tests/test_ui_plane_geometry.cpp
    ../src/runtime/interface_engine/tests/test_ui_tessellation.cpp
    ../src/runtime/interface_engine/tests/test_ui_triangulation.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_batch.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_hit.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_extremes.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_fills.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_interaction.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_recovery.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_strokes.cpp
    ../src/runtime/interface_engine/tests/test_ui_vector_text.cpp
    support/interface_engine/vector_surface.cpp)
target_include_directories(caliper_ui_vector_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(caliper_ui_vector_tests PRIVATE caliper_ui_vector caliper_test_support)
set_target_properties(caliper_ui_vector_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_ui_vector_tests COMMAND caliper_ui_vector_tests)
set_tests_properties(caliper_ui_vector_tests PROPERTIES LABELS "ui;ui_parity" TIMEOUT 0)
caliper_headless_test(caliper_ui_vector_tests)

# The base module of the protocol layer (src/protocol/base): headless, no GPU.
add_executable(caliper_protocol_base_tests support/test_main.cpp ../src/protocol/base/tests/test_thread_role.cpp)
target_link_libraries(caliper_protocol_base_tests PRIVATE caliper_thread_role caliper_test_support)
set_target_properties(caliper_protocol_base_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_protocol_base_tests COMMAND caliper_protocol_base_tests)
set_tests_properties(caliper_protocol_base_tests PROPERTIES TIMEOUT 0)
caliper_headless_test(caliper_protocol_base_tests)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    # The build proves that the test file has no report of Clang Thread Safety Analysis. The second test compiles the
    # file with one function that uses a guarded field with no check, and it reads the refusal of the compiler.
    target_compile_options(caliper_protocol_base_tests PRIVATE -Wthread-safety -Werror=thread-safety)
    set(_thread_role_sysroot)
    if(CMAKE_OSX_SYSROOT)
        set(_thread_role_sysroot -isysroot ${CMAKE_OSX_SYSROOT})
    endif()
    add_test(NAME caliper_thread_role_use_without_check
        COMMAND ${CMAKE_CXX_COMPILER} -std=c++17 -fsyntax-only -Wthread-safety -Werror=thread-safety
            -DCALIPER_THREAD_ROLE_USE_WITHOUT_CHECK
            ${_thread_role_sysroot}
            "-I${CMAKE_SOURCE_DIR}/src"
            "-I$<JOIN:$<TARGET_PROPERTY:doctest::doctest,INTERFACE_INCLUDE_DIRECTORIES>,;-I>"
            "${CMAKE_SOURCE_DIR}/src/protocol/base/tests/test_thread_role.cpp"
        COMMAND_EXPAND_LISTS)
    set_tests_properties(caliper_thread_role_use_without_check PROPERTIES TIMEOUT 0
        PASS_REGULAR_EXPRESSION "requires holding thread role 'thread_'")
endif()

# The message of a skip for each form of its reason (support/gpu_skip.h): headless, no GPU.
add_executable(caliper_gpu_skip_tests support/test_main.cpp commands/test_gpu_skip.cpp)
target_include_directories(caliper_gpu_skip_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests)
target_link_libraries(caliper_gpu_skip_tests PRIVATE caliper_test_support)
set_target_properties(caliper_gpu_skip_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_gpu_skip_tests COMMAND caliper_gpu_skip_tests)
# The skips of the test have no device, also on a lane that requires one.
set_tests_properties(caliper_gpu_skip_tests PROPERTIES TIMEOUT 0 ENVIRONMENT "CALIPER_REQUIRE_GPU=0")
caliper_headless_test(caliper_gpu_skip_tests)

# Login-shell environment loader at startup (src/app/platform/login_shell_env.h):
# tests Finder-like minimal env, shell banner filtering, caller precedence, and hang guard.
add_executable(caliper_login_shell_tests support/test_main.cpp
    "${_desktop}/tests/test_login_shell_env_${_desktop_os}.cpp" "${_login_shell}")
target_include_directories(caliper_login_shell_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_login_shell_tests PRIVATE caliper_test_support caliper_test_run_marker)
set_target_properties(caliper_login_shell_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_login_shell COMMAND caliper_login_shell_tests --test-suite-exclude=long)
set_tests_properties(caliper_login_shell PROPERTIES LABELS "cli;packaging" TIMEOUT 0)

# The Linux stack test redirects the output of the process-wide signal handler. The Mac test
# samples a child, and the child program belongs to the builder tests.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR (APPLE AND CALIPER_WITH_BUILDER))
    add_executable(caliper_thread_stacks_tests support/test_main.cpp)
    if(APPLE)
        target_sources(caliper_thread_stacks_tests PRIVATE commands/platform/test_thread_stacks_mac.cpp)
        add_dependencies(caliper_thread_stacks_tests caliper_acp_test_child)
        target_compile_definitions(caliper_thread_stacks_tests PRIVATE
            CALIPER_ACP_TEST_CHILD="$<TARGET_FILE:caliper_acp_test_child>")
    else()
        target_sources(caliper_thread_stacks_tests PRIVATE commands/platform/test_thread_stacks_linux.cpp)
    endif()
    target_include_directories(caliper_thread_stacks_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(caliper_thread_stacks_tests PRIVATE caliper_test_support caliper_test_run_marker)
    set_target_properties(caliper_thread_stacks_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_thread_stacks COMMAND caliper_thread_stacks_tests)
    set_tests_properties(caliper_thread_stacks PROPERTIES TIMEOUT 0)
    caliper_headless_test(caliper_thread_stacks_tests KEEP_MAC TESTS caliper_thread_stacks)
endif()

if(APPLE)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME caliper_install_script
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/install/test_install_script.py"
        )
        set_tests_properties(caliper_install_script PROPERTIES LABELS "cli;packaging" TIMEOUT 0)
    endif()
endif()

if(APPLE)
    # The native Python binding keeps its callbacks private. Exercise them
    # directly without a Python test hook or a window.
    add_executable(caliper_python_native_tests
        ${CMAKE_SOURCE_DIR}/sdk/python/src/glfw_input.cpp
        ${CMAKE_SOURCE_DIR}/sdk/python/tests/test_glfw_input.cpp
        ${CMAKE_SOURCE_DIR}/sdk/python/src/log_ring.cpp
        ${CMAKE_SOURCE_DIR}/sdk/python/tests/test_log_ring.cpp)
    target_include_directories(caliper_python_native_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/sdk/python/src ${CMAKE_SOURCE_DIR}/sdk/c/include)
    target_link_libraries(caliper_python_native_tests PRIVATE
        caliper_test_support caliper_test_run_marker caliper::sdk glfw imgui)
    add_test(NAME caliper_python_native_tests COMMAND caliper_python_native_tests)
    caliper_headless_test(caliper_python_native_tests)

    add_executable(caliper_mouse_latency_tests interface/test_mouse_latency_mac.mm)
    target_link_libraries(caliper_mouse_latency_tests PRIVATE caliper_background caliper_mouse_latency libcaliper imgui_backends glfw)
    set_source_files_properties(interface/test_mouse_latency_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_mouse_latency_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_mouse_latency_tests COMMAND caliper_mouse_latency_tests)
    set_tests_properties(caliper_mouse_latency_tests PROPERTIES TIMEOUT 0 RESOURCE_LOCK gpu)

    add_executable(caliper_occluded_window_tests interface/test_occluded_window_mac.mm)
    target_link_libraries(caliper_occluded_window_tests PRIVATE caliper_background libcaliper imgui_backends glfw)
    set_source_files_properties(interface/test_occluded_window_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_occluded_window_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_occluded_window_tests COMMAND caliper_occluded_window_tests)
    set_tests_properties(caliper_occluded_window_tests PROPERTIES TIMEOUT 0 RESOURCE_LOCK gpu)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend AND TARGET caliper_builder_session)
    add_executable(caliper_no_image_tests support/test_main.cpp interface/test_occluded_window_linux.cpp)
    target_include_directories(caliper_no_image_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(caliper_no_image_tests PRIVATE caliper_test_support caliper_builder_session
        caliper_background libcaliper imgui_backends glfw volk::volk caliper_test_run_marker)
    set_target_properties(caliper_no_image_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    # A window needs a Vulkan device with CUDA interop. The CPU build still compiles the test.
    if(CALIPER_TEST_VULKAN_CUDA)
        add_test(NAME caliper_no_image_tests COMMAND caliper_no_image_tests)
        set_tests_properties(caliper_no_image_tests PROPERTIES LABELS "gpu;spark" TIMEOUT 0 RESOURCE_LOCK gpu)
    endif()
endif()

# The colormap by keys against map_f32_to_rgba8 for all 2^32 inputs on each boundary range,
# label slow: it exits 77 (skipped) unless CALIPER_SLOW_TESTS=1, so the default run passes over
# it. Run it as a heavy job: CALIPER_SLOW_TESTS=1 ctest -L slow (6 threads at most).
find_package(Threads REQUIRED)
add_executable(caliper_colormap_exhaustive
    interface/test_colormap_exhaustive.cpp)
target_include_directories(caliper_colormap_exhaustive PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_colormap_exhaustive PRIVATE caliper_colormaps caliper_test_load Threads::Threads)
set_target_properties(caliper_colormap_exhaustive PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_colormap_exhaustive COMMAND caliper_colormap_exhaustive)
    set_tests_properties(caliper_colormap_exhaustive PROPERTIES LABELS "slow;long" SKIP_RETURN_CODE 77 TIMEOUT 0
        RUN_SERIAL TRUE)
# Each backend compiles colormap_texture with its own options for the full sweep.
if(TARGET caliper_picture_device)
    add_executable(caliper_colormap_gpu_exhaustive interface/test_colormap_gpu_exhaustive.cpp)
    target_include_directories(caliper_colormap_gpu_exhaustive PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(caliper_colormap_gpu_exhaustive PRIVATE caliper_picture_device caliper_colormaps Threads::Threads)
    set_target_properties(caliper_colormap_gpu_exhaustive PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_colormap_gpu_exhaustive COMMAND caliper_colormap_gpu_exhaustive)
    set_tests_properties(caliper_colormap_gpu_exhaustive PROPERTIES LABELS "slow;long" SKIP_RETURN_CODE 77 TIMEOUT 0
        RUN_SERIAL TRUE RESOURCE_LOCK gpu)
    if(NOT APPLE)
        set_property(TEST caliper_colormap_gpu_exhaustive APPEND PROPERTY LABELS spark)
    endif()
endif()

# Browser and native tests compare the same colormap vectors.
add_subdirectory(support/shaders)

# ---------------------------------------------------------------------------
# The caliper executable's subcommands, run as a user runs them. Each runs and
# exits without a window (cli.h); `caliper dev` and plain `caliper` start
# the app, so no test runs them. The instruments folder of this build stands in
# for an outside build folder. Every entry runs with a controlled environment:
# CALIPER_INSTRUMENT_PATH unset, CALIPER_USER_INSTRUMENTS_DIR in the build tree, and
# CALIPER_DATA_DIR on a folder of its own that must still not exist after the
# run (only `install` without CALIPER_USER_INSTRUMENTS_DIR may create instruments/ in
# it), which proves that the subcommands open no store and create nothing in
# the app-data folder.
# ---------------------------------------------------------------------------
if(TARGET caliper)
    set(_cli_work "${CMAKE_CURRENT_BINARY_DIR}/cli-work")
    function(caliper_cli_test name)
        cmake_parse_arguments(PARSE_ARGV 1 t "DEFAULT_USER_INSTRUMENTS;EMPTY_DATA_DIR"
            "ARGS;EXIT;MATCH;ERROR;CLEAN;STAGE;ALLOW;ENV" "")
        set(data "${_cli_work}/app-data-${name}")
        set(env "--unset=CALIPER_INSTRUMENT_PATH|CALIPER_DATA_DIR=${data}")
        if(NOT t_DEFAULT_USER_INSTRUMENTS)
            string(APPEND env "|CALIPER_USER_INSTRUMENTS_DIR=${_cli_work}/user-instruments-${name}")
        endif()
        if(DEFINED t_ENV)   # more of the run's environment, "|"-separated
            string(APPEND env "|${t_ENV}")
        endif()
        set(defs -DEXE=$<TARGET_FILE:caliper> "-DARGS=${t_ARGS}" -DEXIT=${t_EXIT}
                 "-DENV=${env}" "-DDATA_DIR=${data}")
        foreach(opt MATCH ERROR CLEAN STAGE ALLOW)
            if(DEFINED t_${opt})
                list(APPEND defs "-D${opt}=${t_${opt}}")
            endif()
        endforeach()
        if(t_EMPTY_DATA_DIR)
            list(APPEND defs "-DEMPTY_DATA_DIR=1")
        endif()
        add_test(NAME caliper_cli_${name}
                 COMMAND ${CMAKE_COMMAND} ${defs} -P ${CMAKE_CURRENT_SOURCE_DIR}/commands/cli_run.cmake)
        set_tests_properties(caliper_cli_${name} PROPERTIES LABELS cli TIMEOUT 0)
    endfunction()

    caliper_cli_test(help ARGS "--help" EXIT 0 MATCH "usage: caliper")
    caliper_cli_test(bad_option ARGS "--frobnicate" EXIT 2
        ERROR "unknown option: --frobnicate")
    caliper_cli_test(instruments_needs_folder ARGS "--instruments|--help" EXIT 2
        ERROR "--instruments needs a folder")
    caliper_cli_test(info ARGS "info" EXIT 0
        MATCH "abi_epoch 4.*service caliper\\.ui\\.v1_1")
    caliper_cli_test(list ARGS "list|--instruments|${CMAKE_BINARY_DIR}/instruments" EXIT 0
        MATCH "READY +ai\\.caliperapp\\.hello-world +0\\.1\\.0 ")
    caliper_cli_test(check ARGS "check|${CMAKE_BINARY_DIR}/test-instruments" EXIT 0
        MATCH "1 of 1 instruments pass the checks")
    # An instrument's build folder, its manifests only in build/instruments as
    # caliper_add_instrument() leaves them: check uses that subfolder and says so.
    # Printed folders use the platform's separator, '\' on Windows, so the
    # patterns accept either.
    caliper_cli_test(check_build_folder ARGS "check|${_cli_work}/instrument-build" EXIT 0
        MATCH "^using the instruments in .*instrument-build[/\\]instruments.*1 of 1 instruments pass the checks"
        CLEAN "${_cli_work}/instrument-build"
        STAGE "${CMAKE_BINARY_DIR}/test-instruments|${_cli_work}/instrument-build/instruments")
    caliper_cli_test(check_missing ARGS "check|${_cli_work}/nowhere" EXIT 1
        ERROR "not a folder")
    caliper_cli_test(install ARGS "install|${CMAKE_BINARY_DIR}/test-instruments" EXIT 0
        MATCH "installed ai\\.caliperapp\\.test\\.throwing 0\\.1\\.0 in .*user-instruments-install"
        CLEAN "${_cli_work}/user-instruments-install")
    # Without CALIPER_USER_INSTRUMENTS_DIR install writes instruments/ under the
    # app-data folder, and nothing else there.
    caliper_cli_test(install_default ARGS "install|${CMAKE_BINARY_DIR}/test-instruments" EXIT 0
        MATCH "installed ai\\.caliperapp\\.test\\.throwing 0\\.1\\.0 in .*app-data-install_default[/\\]instruments"
        DEFAULT_USER_INSTRUMENTS ALLOW "instruments")
    caliper_cli_test(new ARGS "new|com.example.cli-made|${_cli_work}/cli-made" EXIT 0
        MATCH "created .*cli-made for instrument com\\.example\\.cli-made"
        CLEAN "${_cli_work}/cli-made")
    caliper_cli_test(new_reserved ARGS "new|test|${_cli_work}/reserved" EXIT 2
        ERROR "the CMake target \"test\" is reserved")

    # The template of `caliper new`, configured, built and tested against
    # this build's installed SDK, then checked with `caliper check`.
    add_test(NAME caliper_cli_new_builds COMMAND "${CMAKE_COMMAND}"
        "-DEXE=$<TARGET_FILE:caliper>"
        "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
        "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-new-build"
        "-DGENERATOR=${CMAKE_GENERATOR}"
        "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DBUILD_TYPE=$<CONFIG>"
        "-DMACOS_MIN=$<$<PLATFORM_ID:Darwin>:${CMAKE_OSX_DEPLOYMENT_TARGET}>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/commands/cli_new_build.cmake")
    set_tests_properties(caliper_cli_new_builds PROPERTIES LABELS "cli;sdk" TIMEOUT 0 COST 34
        RESOURCE_LOCK cmake_install)

    # `caliper build`: the template configured, built and checked against
    # this build's installed SDK, then its clear errors for a missing SDK,
    # CMake or compiler (tests/commands/cli_build.cmake). POSIX only, as build is.
    caliper_cli_test(build_operand ARGS "build" EXIT 2 ERROR "build takes one folder")
    caliper_cli_test(build_instruments ARGS "build|${_cli_work}|--instruments|${_cli_work}" EXIT 2
        ERROR "--instruments applies only to starting the app, dev, list and shot")
    if(NOT WIN32)
        add_test(NAME caliper_cli_build COMMAND "${CMAKE_COMMAND}"
            "-DEXE=$<TARGET_FILE:caliper>"
            "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-build"
            "-DGENERATOR=${CMAKE_GENERATOR}"
            "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DMACOS_MIN=$<$<PLATFORM_ID:Darwin>:${CMAKE_OSX_DEPLOYMENT_TARGET}>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/commands/cli_build.cmake")
        set_tests_properties(caliper_cli_build PROPERTIES LABELS "cli;sdk" TIMEOUT 0 COST 27
            RESOURCE_LOCK cmake_install)
    endif()

    # `caliper shot`: the command-line errors first, which need no GPU and
    # create nothing; an unknown id is found before any folder is made.
    caliper_cli_test(shot_needs_launch ARGS "shot|--out|${_cli_work}/x-shot_needs_launch.png" EXIT 2
        ERROR "shot needs --launch <id>")
    caliper_cli_test(shot_bad_size
        ARGS "shot|--launch|ai.caliperapp.hello-world|--size|0x10|--out|${_cli_work}/x-shot_bad_size.png" EXIT 2
        ERROR "--size takes <W>x<H>")
    caliper_cli_test(shot_option_elsewhere ARGS "list|--frames|3" EXIT 2
        ERROR "--frames applies only to shot")
    caliper_cli_test(shot_unknown_instrument
        ARGS "shot|--instruments|${CMAKE_BINARY_DIR}/instruments|--launch|dev.example.nowhere|--out|${CMAKE_CURRENT_BINARY_DIR}/x-shot_unknown_instrument.png"
        EXIT 1 ERROR "no instrument with the id dev\\.example\\.nowhere")

    # No fallback renderer (renderer core, step 5). Where the platform's
    # renderer cannot start, the app and shot refuse with one message that
    # names it and why, and exit with 1. The test variable
    # CALIPER_TEST_RENDERER_FAIL=1 makes the renderer's start fail, so these run
    # on any machine, with or without a GPU. CALIPER_RENDERER=gl, which asks for
    # the removed OpenGL renderer, is refused before any renderer is made.
    # If the app starts, CALIPER_EXIT_AFTER lets the test check its exit code.
    # A refused run leaves at most the empty data folder. The app and shot
    # resolve the paths in that folder before the renderer starts.
    # The Linux app draws with Vulkan alone, and its texts name no other renderer.
    # (The pattern's "removed." stands for "removed;": a ";" would split the argument.)
    set(_no_renderer "renderer could not start \\(CALIPER_TEST_RENDERER_FAIL=1 made its start fail\\)")
    set(_gl_removed "CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed. unset it")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN)
        set(_no_renderer "the Vulkan ${_no_renderer}\n")
        string(APPEND _gl_removed " to use Vulkan on Linux\n")
    else()
        set(_no_renderer "the (Metal|Vulkan) ${_no_renderer}, and there is no fallback renderer until the WebGPU fallback through Dawn lands")
        string(APPEND _gl_removed ", and Caliper draws with Metal on macOS and Vulkan on Windows")
    endif()
    caliper_cli_test(app_no_renderer ARGS "--hidden" EXIT 1 EMPTY_DATA_DIR
        ENV "--unset=CALIPER_RENDERER|CALIPER_TEST_RENDERER_FAIL=1|CALIPER_EXIT_AFTER=2"
        ERROR "caliper: ${_no_renderer}")
    caliper_cli_test(app_renderer_gl ARGS "--hidden" EXIT 1 EMPTY_DATA_DIR
        ENV "CALIPER_RENDERER=gl|CALIPER_EXIT_AFTER=2" ERROR "caliper: ${_gl_removed}")
    caliper_cli_test(shot_no_renderer
        ARGS "shot|--instruments|${CMAKE_BINARY_DIR}/instruments|--launch|ai.caliperapp.hello-world|--out|${CMAKE_CURRENT_BINARY_DIR}/x-shot_no_renderer.png"
        EXIT 1 EMPTY_DATA_DIR ENV "--unset=CALIPER_RENDERER|CALIPER_TEST_RENDERER_FAIL=1"
        ERROR "caliper: shot cannot draw offscreen: ${_no_renderer}")
    caliper_cli_test(shot_renderer_gl
        ARGS "shot|--instruments|${CMAKE_BINARY_DIR}/instruments|--launch|ai.caliperapp.hello-world|--out|${CMAKE_CURRENT_BINARY_DIR}/x-shot_renderer_gl.png"
        EXIT 1 EMPTY_DATA_DIR ENV "CALIPER_RENDERER=gl"
        ERROR "caliper: shot cannot draw offscreen: ${_gl_removed}")

    # Then real shots of the hello_world fixture: the image has the requested size
    # and is not one flat colour (caliper_png_check), and the run leaves
    # nothing behind (tests/interface/shot_run.cmake). Without a GPU the run is
    # reported as skipped, as the GPU suites do.
    add_executable(caliper_png_check support/png_check.cpp)
    target_include_directories(caliper_png_check PRIVATE ${CMAKE_SOURCE_DIR}/third_party/stb)
    set_target_properties(caliper_png_check PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_png_check hello_world)
    foreach(mode temp data_dir)
        set(name caliper_cli_shot_${mode})
        add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}"
            "-DEXE=$<TARGET_FILE:caliper>"
            "-DCHECK=$<TARGET_FILE:caliper_png_check>"
            "-DINSTRUMENTS=${CMAKE_BINARY_DIR}/instruments"
            "-DID=ai.caliperapp.hello-world" "-DSIZE=640x400" "-DFRAMES=10"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/shot-work-${mode}" "-DMODE=${mode}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/interface/shot_run.cmake")
        set_tests_properties(${name} PROPERTIES LABELS "cli;shot" TIMEOUT 0 RESOURCE_LOCK gpu
            SKIP_REGULAR_EXPRESSION "run skipped: no GPU")
    endforeach()

    # The app-data guard (src/protocol/base/app_paths.h, THE GUARD) as the suite's launches
    # run: the hidden app, a test binary run directly, caliper shot and the
    # Python package's serve(), each with HOME on a stand-in whose app-data
    # folder must never appear (tests/commands/data_guard_run.cmake). The interpreter
    # is the builder's test Python when it is set, else the one found.
    if(NOT WIN32)
        set(_guard_python "")
        if(CALIPER_BUILDER_TEST_PYTHON)
            set(_guard_python "${CALIPER_BUILDER_TEST_PYTHON}")
        else()
            find_package(Python3 COMPONENTS Interpreter QUIET)
            if(Python3_FOUND)
                set(_guard_python "${Python3_EXECUTABLE}")
            endif()
        endif()
        add_test(NAME caliper_test_data_guard COMMAND "${CMAKE_COMMAND}"
            "-DEXE=$<TARGET_FILE:caliper>"
            "-DEMBED_TESTS=$<TARGET_FILE:caliper_embed_tests>"
            "-DINSTRUMENTS=${CMAKE_BINARY_DIR}/instruments"
            "-DPYTHON=${_guard_python}"
            "-DPYTHON_DIR=${CMAKE_SOURCE_DIR}/sdk/python"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/data-guard-work"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/commands/data_guard_run.cmake")
        set_tests_properties(caliper_test_data_guard PROPERTIES LABELS "cli;shot" TIMEOUT 0 RESOURCE_LOCK gpu)
    endif()

    caliper_cli_test(serve_operand ARGS "serve|extra" EXIT 2 ERROR "serve takes no operands")
    caliper_cli_test(serve_option_elsewhere ARGS "list|--port|1" EXIT 2
        ERROR "--port applies only to serve")
    # caliper serve as a process (tests/commands/test_cli.cpp): it prints its link,
    # serves a viewer and a producer, stops on SIGTERM with BYE to both and
    # leaves neither its hub file nor a listening socket. POSIX only.
    caliper_cli_test(setup_remove_needs_feature ARGS "setup|--remove" EXIT 2
        ERROR "setup --remove needs at least one feature")
    caliper_cli_test(demo_bad_action ARGS "demo|bogus" EXIT 2
        ERROR "unknown demo action: bogus")
    if(NOT WIN32)
        add_test(NAME caliper_cli_url_stdin
                 COMMAND caliper_cli_tests "--test-case=cli: --url stdin keeps the input out of startup errors")
        set_tests_properties(caliper_cli_url_stdin PROPERTIES LABELS cli TIMEOUT 0
            ENVIRONMENT "CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>;CALIPER_AGENT_OFFLINE=1")
        add_test(NAME caliper_cli_serve
                 COMMAND caliper_cli_tests "--test-case=cli: caliper serve runs as a process*")
        set_tests_properties(caliper_cli_serve PROPERTIES LABELS cli TIMEOUT 0
            ENVIRONMENT "CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>;CALIPER_AGENT_OFFLINE=1")
        add_test(NAME caliper_cli_demo
                 COMMAND caliper_cli_tests "--test-case=cli demo: caliper demo runs as a process*")
        set_tests_properties(caliper_cli_demo PROPERTIES LABELS cli TIMEOUT 0
            ENVIRONMENT "CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>;CALIPER_AGENT_OFFLINE=1")
    endif()

    # Caliper API as a process (src/app/api/tests/platform/test_api_posix.cpp): `caliper shot --api` on the
    # hello_world fixture, every endpoint, the capture as a PNG of the shot's size,
    # the stream's handshake on /v3/stream and /v0/stream, the native viewer
    # attached through /v3/stream, and a clean stop on SIGTERM. No window: shot
    # draws offscreen. Without a GPU the run is reported as skipped, as the
    # shot runs do. POSIX only.
    caliper_cli_test(api_elsewhere ARGS "list|--api" EXIT 2
        ERROR "--api applies only to starting the app, dev and shot")
    caliper_cli_test(hidden_elsewhere ARGS "shot|--hidden|--launch|x|--out|${_cli_work}/x-hidden_elsewhere.png" EXIT 2
        ERROR "--hidden applies only to starting the app and dev")
    caliper_cli_test(workspace_elsewhere ARGS "info|--workspace|${_cli_work}/ws" EXIT 2
        ERROR "--workspace applies only to starting the app, dev, shot and list")
    # On Windows the pieces that have not run there as a process yet are
    # refused before anything starts, with exit code 1 and one message
    # (cli.h, windows_unavailable); no window opens and nothing is written.
    if(WIN32)
        caliper_cli_test(windows_serve ARGS "serve|--port|0" EXIT 1
            ERROR "caliper serve is not available on Windows")
        caliper_cli_test(windows_build ARGS "build|${_cli_work}" EXIT 1
            ERROR "caliper build is not available on Windows")
        caliper_cli_test(windows_setup ARGS "setup" EXIT 1
            ERROR "caliper setup is not available on Windows")
        caliper_cli_test(windows_demo ARGS "demo" EXIT 1
            ERROR "caliper demo is not available on Windows")
        caliper_cli_test(windows_api ARGS "--api|--api-port|0" EXIT 1
            ERROR "Caliper API \\(--api\\) is not available on Windows")
        caliper_cli_test(windows_shot_api
            ARGS "shot|--launch|ai.caliperapp.hello-world|--out|${_cli_work}/x-windows_shot_api.png|--api" EXIT 1
            ERROR "Caliper API \\(--api\\) is not available on Windows")
        caliper_cli_test(windows_url ARGS "--url|ws://127.0.0.1:9/v3/stream?token=x" EXIT 1
            ERROR "attaching to a stream \\(--url\\) is not available on Windows")
    endif()
    if(NOT WIN32)
        add_test(NAME caliper_cli_api
                 COMMAND caliper_api_tests "--test-case=api: caliper shot --api serves*")
        # With caliper-viewer built, the native viewer also attaches through
        # /v3/stream on the API port (headless, no window).
        # The app passes its environment on to any caliper-agent it starts
        # (src/app/builder/inline_chat_app.cpp), so the switch is here too, beside
        # the tree-wide one of caliper_offline_tests().
        set(_api_env "CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>"
                     "CALIPER_TEST_INSTRUMENTS=${CMAKE_BINARY_DIR}/instruments" "CALIPER_AGENT_OFFLINE=1")
        if(TARGET caliper-viewer)
            list(APPEND _api_env "CALIPER_TEST_VIEWER_EXE=$<TARGET_FILE:caliper-viewer>")
            add_executable(caliper_viewer_log_tests interface/test_viewer_log.cpp)
            set_source_files_properties(interface/test_viewer_log.cpp PROPERTIES
                COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
            target_link_libraries(caliper_viewer_log_tests PRIVATE caliper_test_support caliper_net
                "-framework Metal" "-framework Foundation")
            add_test(NAME caliper_viewer_log COMMAND caliper_viewer_log_tests)
            set_tests_properties(caliper_viewer_log PROPERTIES LABELS "cli;live" TIMEOUT 0 RESOURCE_LOCK gpu
                ENVIRONMENT "${_api_env}" SKIP_RETURN_CODE 77)
        endif()
        set_tests_properties(caliper_cli_api PROPERTIES LABELS "cli;shot;api" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "${_api_env}"
            SKIP_REGULAR_EXPRESSION "run skipped: no GPU")
        # The real app with its window never shown (--hidden, the mechanism of
        # tests/support/glfw_background.h) and Caliper API: every endpoint, the capture
        # of the hidden window's frame, the stream on /v3/stream, and a normal
        # close on SIGTERM. Skipped without a GPU device.
        add_test(NAME caliper_cli_app_hidden
                 COMMAND caliper_api_tests "--test-case=api: the hidden app serves*")
        set_tests_properties(caliper_cli_app_hidden PROPERTIES LABELS "cli;api" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "${_api_env}"
            SKIP_RETURN_CODE 77)
        # Only the hidden viewer needs a GPU. The run commands have a headless entry.
        add_executable(caliper_live_controls_tests interface/test_live_controls.cpp)
        target_link_libraries(caliper_live_controls_tests PRIVATE caliper_test_support caliper_net)
        add_test(NAME caliper_app_live_controls COMMAND caliper_live_controls_tests)
        set_tests_properties(caliper_app_live_controls PROPERTIES LABELS "cli;live" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "${_api_env}" SKIP_RETURN_CODE 77)
    endif()
endif()

# ---------------------------------------------------------------------------
# caliper_gfx_tests — windowed, pixel-exact tensor->texture proof (§16).
# Separate binary because it pulls in the platform's renderer (NOT
# caliper_host_lib): it links the renderer + bridge sources directly into the
# exe/gfx-test scope. Registered under the "gfx" label so `ctest -L gfx` selects
# it. Without a GUI session or a device every case skips (support/gpu_skip.h): counted,
# and the binary exits 77, which SKIP_RETURN_CODE turns into ctest "Skipped"
# rather than "Passed".
# CALIPER_REQUIRE_GPU=1 makes those skips failures on a lane that must have a
# GPU.
add_executable(caliper_gfx_tests
    support/gfx/gfx_main.cpp
    interface/gfx/gfx_tensor_bridge.cpp
)
target_include_directories(caliper_gfx_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(caliper_gfx_tests PRIVATE
    caliper_test_support caliper_tensor_bridge caliper::sdk caliper::ui_stack ${CALIPER_WINDOW_LIBS})
set_target_properties(caliper_gfx_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)

# On Apple, the §16 matrix runs on the Metal backend (C5). Link the
# Metal HostRenderer backend and compile the harness itself as Objective-C++
# with ARC so it can allocate the raw MTLBuffers the device paths consume and
# blit textures back for verification.
target_link_libraries(caliper_gfx_tests PRIVATE caliper_background)
if(APPLE)
    target_link_libraries(caliper_gfx_tests PRIVATE caliper_background caliper_metal_backend)
    target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/gfx_tensor_bridge_mac.cpp)
    set_source_files_properties(interface/gfx/platform/gfx_tensor_bridge_mac.cpp PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    # The graphics layer's rows on Metal (src/compute/gfx), on the same renderer's device.
    target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/gfx_layer_mac.cpp)
    target_link_libraries(caliper_gfx_tests PRIVATE caliper_gfx)
    target_include_directories(caliper_gfx_tests PRIVATE ${CMAKE_SOURCE_DIR}/third_party/stb)
    set_source_files_properties(interface/gfx/platform/gfx_layer_mac.cpp PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    # The colormap by keys through the layer: the texture path's compute form and the points'
    # vertex stage, from layer and imported buffers, against map_f32_to_rgba8.
    target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/gfx_colormap_mac.cpp)
    set_source_files_properties(interface/gfx/platform/gfx_colormap_mac.cpp PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
endif()

# With a Vulkan renderer the §16 matrix runs on it (CPU-staged path), plus
# hardware-gated CUDA device-path + alloc_shared byte-exact tests. Link the
# Vulkan backend and the adapter that supplies its device allocations.
if(TARGET caliper_vulkan_backend)
    target_link_libraries(caliper_gfx_tests PRIVATE caliper_vulkan_backend caliper_device)
    target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/gfx_tensor_bridge_linux_win.cpp
        interface/gfx/platform/test_import_linux_win.cpp support/gfx/platform/cuda_block_linux_win.cpp)
    if(WIN32)
        target_sources(caliper_gfx_tests PRIVATE support/gfx/platform/cuda_block_win.cpp
            interface/gfx/platform/test_buffer_path_win.cpp)
    else()
        target_sources(caliper_gfx_tests PRIVATE support/gfx/platform/cuda_block_linux.cpp)
        if(CALIPER_TEST_VULKAN_CUDA AND TARGET CUDA::cudart)
            target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/test_vulkan_tensors_linux.cpp)
            target_link_libraries(caliper_gfx_tests PRIVATE CUDA::cudart)
        endif()
    endif()
endif()
if(NOT APPLE)
    # The Dock case stays registered even where the graphics matrix has no backend.
    target_sources(caliper_gfx_tests PRIVATE interface/gfx/platform/dock_linux_win.cpp)
endif()

add_test(NAME caliper_gfx_tests COMMAND caliper_gfx_tests --test-suite-exclude=long)
set_tests_properties(caliper_gfx_tests PROPERTIES LABELS "gfx" TIMEOUT 0 SKIP_RETURN_CODE 77 COST 24 RESOURCE_LOCK gpu
    ENVIRONMENT "CALIPER_MATCH_REFERENCES=${CMAKE_SOURCE_DIR}/tests/support/match_references")

# caliper_gfx_scene_tests: the scene view's rows of the graphics suite, offscreen on the device of the pictures.
# Scenes from wire protocol 3.2 messages go to the live views' scene view, which draws its shapes with the library
# pieces. The rows of the examples draw programs in the same view.
if(TARGET caliper_picture_device AND TARGET caliper_draw_host)
    add_executable(caliper_gfx_scene_tests support/gfx/gfx_main.cpp interface/gfx/gfx_scene_view.cpp
        interface/gfx/gfx_scene_piece_form.cpp interface/gfx/gfx_pieces.cpp ${CALIPER_SCENE_VIEW_SOURCES})
    target_include_directories(caliper_gfx_scene_tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}/stb")
    target_link_libraries(caliper_gfx_scene_tests PRIVATE caliper_draw_host caliper_scene caliper_net
        caliper_tensor_bridge caliper::sdk caliper_picture_device)
    target_compile_definitions(caliper_gfx_scene_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
        CALIPER_MATCH_SUITE="scene_view")
    set_target_properties(caliper_gfx_scene_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_gfx_scene_tests COMMAND caliper_gfx_scene_tests --test-suite-exclude=long)
    set_tests_properties(caliper_gfx_scene_tests PROPERTIES LABELS gfx TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu
        ENVIRONMENT "CALIPER_MATCH_REFERENCES=${CMAKE_SOURCE_DIR}/tests/support/match_references")
    if(NOT APPLE)
        set_property(TEST caliper_gfx_scene_tests APPEND PROPERTY LABELS spark)
    endif()
    caliper_long_cases(caliper_gfx_scene_tests)
endif()

# Tensor memory for offscreen cores. The SDK already supplies the Metal shared buffer.
if(APPLE)
    add_library(caliper_picture_buffer STATIC support/gfx/platform/picture_buffer_mac.mm
        ../sdk/cpp/tests/test_metal_buf.mm)
    target_include_directories(caliper_picture_buffer PRIVATE "${CMAKE_SOURCE_DIR}/sdk/cpp/tests")
    target_compile_options(caliper_picture_buffer PRIVATE -fobjc-arc)
    set_target_properties(caliper_picture_buffer PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(caliper_picture_buffer PRIVATE "-framework Metal" "-framework Foundation")
elseif(TARGET caliper_picture_device AND TARGET CUDA::cudart)
    add_library(caliper_picture_buffer STATIC support/gfx/platform/picture_buffer_linux.cpp
        support/gfx/platform/cuda_block_linux.cpp support/gfx/platform/cuda_block_linux_win.cpp)
    target_link_libraries(caliper_picture_buffer PRIVATE CUDA::cudart caliper_device)
endif()
if(TARGET caliper_picture_buffer)
    target_include_directories(caliper_picture_buffer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(caliper_picture_buffer PUBLIC caliper::sdk PRIVATE caliper_test_support)
    target_compile_features(caliper_picture_buffer PRIVATE cxx_std_17)
endif()

# caliper_gfx_texture_tests: the texture path's rows of the graphics suite (tests/interface/gfx/
# gfx_texture_path.cpp). Each case puts a tensor into a texture through the tensor bridge, an embed
# view or a heatmap or image live view of an offscreen core and reads it back, against the
# committed record of tests/support/gfx/references/texture_path.txt and the CPU reference. Labelled gfx
# with caliper_gfx_tests; skips (77) without a GPU.
if(TARGET caliper_picture_buffer)
    add_executable(caliper_gfx_texture_tests interface/gfx/gfx_texture_path.cpp
        interface/gfx/test_texture_transfers.cpp)
    target_link_libraries(caliper_gfx_texture_tests PRIVATE caliper_test_support libcaliper caliper::sdk
        caliper_picture_buffer caliper_picture_device)
    target_include_directories(caliper_gfx_texture_tests PRIVATE ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/third_party/stb)
    target_compile_definitions(caliper_gfx_texture_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
    set_target_properties(caliper_gfx_texture_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_gfx_texture_tests COMMAND caliper_gfx_texture_tests)
    set_tests_properties(caliper_gfx_texture_tests PROPERTIES LABELS "gfx;long" TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_gfx_texture_tests")
    if(NOT APPLE)
        set_property(TEST caliper_gfx_texture_tests APPEND PROPERTY LABELS spark)
    endif()
endif()

# ---------------------------------------------------------------------------
# caliper_export_tests — the host's PNG writers (export_service.h), the service
# registry, and the Metal window capture. Links libcaliper and the Metal backend.
# The live Metal cases skip with no GPU (counted; exit 77 -> ctest "Skipped",
# support/gpu_skip.h); the PNG writer and registry cases are GPU-free. Own "export" label
# so `ctest -L gfx` is untouched.
# ---------------------------------------------------------------------------
add_executable(caliper_export_tests interface/test_export.cpp)
if(WIN32)
    target_sources(caliper_export_tests PRIVATE interface/platform/test_export_win.cpp)
endif()
target_include_directories(caliper_export_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/third_party/stb)
target_link_libraries(caliper_export_tests PRIVATE
    caliper_test_support libcaliper caliper::sdk caliper::sdk_testing
    caliper::ui_stack ${CALIPER_WINDOW_LIBS} caliper_test_run_marker)
set_target_properties(caliper_export_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_link_libraries(caliper_export_tests PRIVATE caliper_background)
if(APPLE)
    # ObjC++ + ARC for the Metal device query of the live cases.
    target_sources(caliper_export_tests PRIVATE interface/platform/test_export_mac.cpp)
    target_include_directories(caliper_export_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    set_source_files_properties(interface/platform/test_export_mac.cpp PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    if(CALIPER_WITH_TORCH)
        set_target_properties(caliper_export_tests PROPERTIES
            BUILD_RPATH "${LIBTORCH_DIR}/lib")
    endif()
endif()
add_test(NAME caliper_export_tests COMMAND caliper_export_tests)
# The stores this binary opens go to a work folder, never the user's app-data.
set_tests_properties(caliper_export_tests PROPERTIES ENVIRONMENT
    "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_export_tests")
set_tests_properties(caliper_export_tests PROPERTIES LABELS "export" TIMEOUT 0
    SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)

# ---------------------------------------------------------------------------
# caliper_torch_tests — the instrument-side torch adapter (adapters/torch.hpp).
# A SEPARATE binary because it links libtorch: keeping torch out of
# the module suites spares the fast unit suite the torch link cost. The MPS
# cases skip when no MPS device is present (exit 77).
# ---------------------------------------------------------------------------
if(CALIPER_WITH_TORCH)   # torch-linking test binaries; closed below
add_executable(caliper_torch_tests ../sdk/instrument/tests/test_torch_adapter.cpp)
if(_adapter_device STREQUAL "cuda")
    target_sources(caliper_torch_tests PRIVATE ../sdk/instrument/tests/platform/test_adapter_cuda.cpp)
elseif(_adapter_device STREQUAL "mac")
    target_sources(caliper_torch_tests PRIVATE ../sdk/instrument/tests/platform/test_adapter_mac.cpp)
endif()
target_include_directories(caliper_torch_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
caliper_test_needs_torch_dlls(caliper_torch_tests)
target_link_libraries(caliper_torch_tests PRIVATE
    caliper_test_support caliper::sdk "${TORCH_LIBRARIES}")
set_target_properties(caliper_torch_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
# adapters/exportable_pool.hpp includes <caliper/caliper.hpp> for caliper::Bridge;
# the SDK sugar header pulls in the imgui/implot UI-stack headers, so this target
# needs their include directories.
target_link_libraries(caliper_torch_tests PRIVATE caliper::ui_stack)
if(APPLE OR UNIX)
    set_target_properties(caliper_torch_tests PROPERTIES
        BUILD_RPATH "${LIBTORCH_DIR}/lib")
endif()
if(APPLE)
    # adapters/torch.hpp reaches the producer MTLCommandQueue through the C
    # ObjC runtime (objc_msgSend/sel_registerName), so any macOS TU
    # including it must link libobjc.
    target_link_libraries(caliper_torch_tests PRIVATE objc)
endif()

add_test(NAME caliper_torch_tests COMMAND caliper_torch_tests)
if(CALIPER_TEST_VULKAN_CUDA AND _adapter_device STREQUAL "cuda")
    # The CUDA adapter needs a device with the Torch stream API.
    set_tests_properties(caliper_torch_tests PROPERTIES LABELS "torch;spark")
else()
    set_tests_properties(caliper_torch_tests PROPERTIES LABELS "torch")
endif()
set_tests_properties(caliper_torch_tests PROPERTIES TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)
endif()  # CALIPER_WITH_TORCH (caliper_torch_tests)

# ---------------------------------------------------------------------------
# caliper_embed_tests — the embed C ABI (caliper/embed.h) battery (R4 L2a).
# Links libcaliper (the embeddable core) and drives it as an embedder would:
# offscreen core -> load the hello_world fixture -> pump -> read_pixels -> shutdown,
# plus the refusal gates. Needs a live GPU for the pixel cases (skips like the
# gfx suite when none is present: counted, exit 77 -> ctest "Skipped"); the
# gate cases are GPU-free.
# ---------------------------------------------------------------------------
# install/embed_c_check.c compiles the embed headers as C and checks the version macros.
add_executable(caliper_embed_tests interface/test_embed.cpp install/embed_c_check.c)
if(APPLE)
    target_sources(caliper_embed_tests PRIVATE interface/platform/test_embed_mac.cpp)
else()
    target_sources(caliper_embed_tests PRIVATE interface/platform/test_embed_linux_win.cpp)
endif()
if(WIN32)
    target_sources(caliper_embed_tests PRIVATE interface/platform/stderr_win.cpp)
else()
    target_sources(caliper_embed_tests PRIVATE interface/platform/stderr_posix.cpp)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_WITH_VULKAN)
    target_sources(caliper_embed_tests PRIVATE interface/platform/advice_linux.cpp)
else()
    target_sources(caliper_embed_tests PRIVATE interface/platform/advice_desktop.cpp)
endif()
# libcaliper only. Thus this binary links exactly as a
# third-party embedder (the Python extension) would, so it proves libcaliper's
# own link interface is self-sufficient.
target_link_libraries(caliper_embed_tests PRIVATE
    caliper_test_support libcaliper caliper::sdk caliper_test_run_marker)
# The include path starts at src/ because the host case needs the process
# bridge + renderer (white-box) to byte-compare the tensor->texture upload the
# embed core wired against the shared CPU reference (host_services.h,
# tensor_bridge.h, renderer/host_renderer.h).
target_include_directories(caliper_embed_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(caliper_embed_tests PRIVATE
    CALIPER_TEST_INSTRUMENTS_DIR="${CMAKE_BINARY_DIR}/instruments")
set_target_properties(caliper_embed_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
# The offscreen case composites + reads back the hello_world fixture, so its dylib
# and manifest must exist in build/instruments before the test runs. When libtorch is
# enabled, mnist is the second distinct instrument the swap cases load.
add_dependencies(caliper_embed_tests hello_world)
if(CALIPER_WITH_TORCH)
    add_dependencies(caliper_embed_tests mnist)
    caliper_test_needs_torch_dlls(caliper_embed_tests)
    if(APPLE OR UNIX)
        set_target_properties(caliper_embed_tests PROPERTIES
            BUILD_RPATH "${LIBTORCH_DIR}/lib")
    endif()
else()
    target_compile_definitions(caliper_embed_tests PRIVATE CALIPER_TESTS_NO_TORCH_INSTRUMENTS=1)
endif()
add_test(NAME caliper_embed_tests COMMAND caliper_embed_tests)
# The stores this binary opens go to a work folder, never the user's app-data.
set_tests_properties(caliper_embed_tests PROPERTIES ENVIRONMENT
    "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_embed_tests")
set_tests_properties(caliper_embed_tests PROPERTIES TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)

include(commands/native_examples.cmake)

# The proxies of an instrument process exchange the child protocol and a real Arrow stream with the
# services of an embed core. The core selects a renderer, thus the entry holds the GPU lock.
if(TARGET caliper_process_services)
    add_executable(caliper_instrument_process_tests commands/test_service_proxies.cpp interface/platform/stderr_posix.cpp)
    target_link_libraries(caliper_instrument_process_tests PRIVATE
        caliper_builder_test_main caliper_process_services arrow_static caliper_test_run_marker)
    target_include_directories(caliper_instrument_process_tests PRIVATE
        ${apache_arrow_SOURCE_DIR}/cpp/src ${apache_arrow_BINARY_DIR}/src)
    set_target_properties(caliper_instrument_process_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_instrument_process_tests COMMAND caliper_instrument_process_tests)
    set_tests_properties(caliper_instrument_process_tests PROPERTIES LABELS module TIMEOUT 0 SKIP_RETURN_CODE 77
        RESOURCE_LOCK gpu ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_instrument_process_tests")
endif()

# A host program can end with a live core. The test starts one and reads its exit code.
add_executable(caliper_core_exit_host interface/core_exit_host.cpp)
target_link_libraries(caliper_core_exit_host PRIVATE libcaliper caliper::sdk caliper_test_run_marker)
set_target_properties(caliper_core_exit_host PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
caliper_module_tests(core_exit KEEP_MAC SOURCES interface/test_core_exit.cpp
    LIBS caliper_child_process caliper_stores caliper_test_run_marker)
target_compile_definitions(caliper_core_exit_tests PRIVATE
    CALIPER_CORE_EXIT_HOST="$<TARGET_FILE:caliper_core_exit_host>")
add_dependencies(caliper_core_exit_tests caliper_core_exit_host)

# ---------------------------------------------------------------------------
# caliper_live_tests — the live-streaming attach (src/runtime/live, sdk/c/include/caliper/
# live.h): client segments + viewer-side attach driven in ONE process over an
# offscreen core. Links exactly like caliper_embed_tests. GPU cases skip
# without a device (counted; exit 77 -> ctest "Skipped", support/gpu_skip.h).
# ---------------------------------------------------------------------------
if(APPLE)   # the live session code is macOS-only so far
add_executable(caliper_live_tests interface/test_live.cpp)
target_link_libraries(caliper_live_tests PRIVATE
    caliper_test_support libcaliper caliper::sdk caliper_test_run_marker)
target_include_directories(caliper_live_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
set_target_properties(caliper_live_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(APPLE)
    set_source_files_properties(interface/test_live.cpp PROPERTIES
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
endif()
# The network part (interface/test_live_net.cpp): a fake wire protocol v3 producer on
# loopback (net/ws.h server, net/wire.h encoder) streams every kind to a core
# attached by URL (caliper_core_live_attach_url, live_net_source.h).
target_sources(caliper_live_tests PRIVATE interface/test_live_net.cpp)
# The app's program host over the builder session (AppProgramHost in
# live_programs.h): the status items of program.status and the `program`
# events. Only this file sees the builder half of the header. The live catalog
# is for the step history case of interface/test_live_net.cpp.
if(CALIPER_WITH_BUILDER)
    target_sources(caliper_live_tests PRIVATE ../src/runtime/live/tests/test_live_programs_host.cpp)
    target_link_libraries(caliper_live_tests PRIVATE caliper_builder_session caliper_catalog_providers)
endif()
# The 3.1 golden frames (tests/support/fixtures/wire_v3/v3_1) that the native source
# must tolerate.
target_compile_definitions(caliper_live_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME caliper_live_tests COMMAND caliper_live_tests)
# The stores this binary opens go to a work folder, never the user's app-data.
set_tests_properties(caliper_live_tests PROPERTIES ENVIRONMENT
    "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_live_tests")
set_tests_properties(caliper_live_tests PROPERTIES TIMEOUT 0 COST 20 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)
# The label selects this suite (the network receiver and the shared-memory session) for the stress shard of
# tsan-all (tools/sanitizers/sanitize.sh, STRESS_LABELS). No other selection reads it.
set_tests_properties(caliper_live_tests PROPERTIES LABELS "live_session")

endif()  # APPLE (live session tests)

# caliper_live_views_tests — the typed live views (caliper/live_views.h): apply
# heatmap/image/points/series/histogram snapshots to an offscreen core and read
# textures/values back. Same link set as caliper_live_tests. GPU cases skip
# like there (exit 77 -> ctest "Skipped").
if(TARGET caliper_picture_buffer)
add_executable(caliper_live_views_tests interface/test_live_views.cpp)
target_link_libraries(caliper_live_views_tests PRIVATE
    caliper_test_support libcaliper caliper::sdk caliper_test_run_marker caliper_picture_buffer)
target_include_directories(caliper_live_views_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
set_target_properties(caliper_live_views_tests PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_live_views_tests COMMAND caliper_live_views_tests)
# The stores this binary opens go to a work folder, never the user's app-data.
set_tests_properties(caliper_live_views_tests PROPERTIES ENVIRONMENT
    "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_live_views_tests")
set_tests_properties(caliper_live_views_tests PROPERTIES TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)

if(NOT APPLE)
    set_property(TEST caliper_live_views_tests APPEND PROPERTY LABELS spark)
endif()
endif()

# caliper_gfx_views_tests — the graphics suite's rows of the live views drawn by an offscreen core
# (tests/interface/gfx/gfx_points_view.cpp), with saved PNG references under tests/match_references.
# Labelled gfx with caliper_gfx_tests. The points view draws with the library pieces, which only a build with
# the builder part has.
if(CALIPER_WITH_BUILDER AND TARGET caliper_picture_buffer)
add_executable(caliper_gfx_views_tests interface/gfx/gfx_points_view.cpp)
target_link_libraries(caliper_gfx_views_tests PRIVATE caliper_test_support libcaliper caliper::sdk caliper_picture_buffer)
if(APPLE)
    target_sources(caliper_gfx_views_tests PRIVATE support/gfx/platform/point_sprites_mac.mm)
    set_source_files_properties(support/gfx/platform/point_sprites_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_gfx_views_tests PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
else()
    target_sources(caliper_gfx_views_tests PRIVATE support/gfx/platform/point_sprites_linux.cpp)
    target_link_libraries(caliper_gfx_views_tests PRIVATE Vulkan::Headers caliper_device)
endif()
target_include_directories(caliper_gfx_views_tests PRIVATE ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/third_party/stb)
target_compile_definitions(caliper_gfx_views_tests PRIVATE CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
    CALIPER_MATCH_SUITE="points_view")
set_target_properties(caliper_gfx_views_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_gfx_views_tests COMMAND caliper_gfx_views_tests --test-suite-exclude=long)
set_tests_properties(caliper_gfx_views_tests PROPERTIES LABELS "gfx" TIMEOUT 0 SKIP_RETURN_CODE 77 COST 25 RESOURCE_LOCK gpu ENVIRONMENT
    "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_gfx_views_tests;CALIPER_MATCH_REFERENCES=${CMAKE_SOURCE_DIR}/tests/support/match_references")
if(NOT APPLE)
    set_property(TEST caliper_gfx_views_tests APPEND PROPERTY LABELS spark)
endif()
endif()

# The hosted core needs a renderer object even for CPU data with no draw.
if(TARGET caliper_catalog_providers_tests AND (TARGET caliper_metal_backend OR TARGET caliper_vulkan_backend))
    target_sources(caliper_catalog_providers_tests PRIVATE interface/test_live_view_audio_grid.cpp)
endif()

# The instrument acceptance test (design/instruments.md, Acceptance Test): a script whose only
# Caliper line is caliper.watch(model, optimizer), the hidden app attached to it, and caliper-mcp
# as a child. tests/acceptance/instruments/driver.py runs tests/acceptance/instruments/transcript.jsonl through the MCP tools.
# All desktop drivers reserve exit 77 for a machine without a supported GPU.
# CALIPER_ACCEPTANCE_PYTHON names a Python with torch; the builder's test Python or the one found is the default.
if(NOT WIN32 AND CALIPER_WITH_BUILDER)
    set(CALIPER_ACCEPTANCE_PYTHON "" CACHE FILEPATH "A Python with torch for the instrument acceptance test; empty uses the test Python")
    set(_acceptance_python "${CALIPER_ACCEPTANCE_PYTHON}")
    if(NOT _acceptance_python AND CALIPER_BUILDER_TEST_PYTHON)
        set(_acceptance_python "${CALIPER_BUILDER_TEST_PYTHON}")
    endif()
    if(NOT _acceptance_python)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_FOUND)
            set(_acceptance_python "${Python3_EXECUTABLE}")
        endif()
    endif()
    if(_acceptance_python)
        add_test(NAME caliper_instrument_acceptance COMMAND "${_acceptance_python}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/instruments/driver.py"
            --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
            --work "${CMAKE_CURRENT_BINARY_DIR}/instrument-work")
        set_tests_properties(caliper_instrument_acceptance PROPERTIES LABELS "instruments;acceptance" TIMEOUT 0
            SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
    endif()
endif()

# The hub driver trains two models and attaches the native viewer to each session.
# The viewer uses Metal even in headless mode.
if(TARGET caliper-viewer AND _acceptance_python)
    add_test(NAME caliper_hub_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_CURRENT_SOURCE_DIR}/commands/hub/e2e.py" --build "$<TARGET_FILE_DIR:caliper>")
    set_tests_properties(caliper_hub_acceptance PROPERTIES LABELS "hub;acceptance" TIMEOUT 0 RESOURCE_LOCK gpu)
endif()

# The release job runs CTest before it builds the Python extensions. This
# preflight needs neither the extensions nor the device fixtures in conftest.
if(APPLE AND _acceptance_python)
    add_test(NAME caliper_headless_native_py COMMAND "${_acceptance_python}" -m pytest --noconftest -q -p no:cacheprovider
        "${CMAKE_SOURCE_DIR}/sdk/python/tests/test_headless_native.py")
    set_tests_properties(caliper_headless_native_py PROPERTIES LABELS "embed" TIMEOUT 0
        ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/sdk/python")
endif()

# The tests of Caliper Py with the hidden app of this build: a script serves a scene, and the app draws it and
# sends picks, or the app attaches to a stream of its Sessions list. Each file has one case. pytest ends a run that
# skipped its case with exit code 0, thus the reason that test_scene_app.py gives for a missing Metal device marks
# the entry as not run. Each other cause fails it. With -qq the last line of the output is this reason, which
# tools/ci/ctest_summary.py reads.
if(APPLE AND _acceptance_python)
    foreach(_app_test scene_app scene_pieces_app scene_events stream_list_app)
        add_test(NAME caliper_${_app_test}_py COMMAND "${_acceptance_python}" -m pytest -qq -rs -p no:cacheprovider
            "${CMAKE_SOURCE_DIR}/sdk/python/tests/test_${_app_test}.py")
        set_tests_properties(caliper_${_app_test}_py PROPERTIES LABELS "live" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/sdk/python;CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>"
            SKIP_REGULAR_EXPRESSION "SKIPPED .* no Metal device")
    endforeach()
endif()

# The acceptance test of instrument building (design/instrument-interface.md, Acceptance Test): the hidden app with
# no script, and caliper-mcp as a child. tests/acceptance/instrument_building/driver.py builds an instrument through the MCP
# tools on a managed run of tests/instrument_building/train.py (a terrain from the surface operator, the loss line,
# state, controls, a time cursor, bound text, annotations and layout shares), checks each part by state, events and
# panel data, and compares the SHA-256 of the app, caliper-mcp and the Python package before and after.
if(NOT WIN32 AND CALIPER_WITH_BUILDER AND _acceptance_python)
    add_test(NAME caliper_instrument_building_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/instrument_building/driver.py"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/instrument-building-work"
        --capture-dir "${CMAKE_CURRENT_BINARY_DIR}/instrument-building-captures")
    set_tests_properties(caliper_instrument_building_acceptance PROPERTIES LABELS "instrument_building;acceptance"
        TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
endif()

# The acceptance test of hosted runs (design/hosted-runs.md): the hidden app with no script, and caliper-mcp as a
# child. tests/acceptance/hosted_runs/driver.py runs tests/acceptance/hosted_runs/transcript.jsonl through the MCP tools: the model runner starts
# tests/hosted_runs/train.py as a managed run, forks it, draws both loss curves, stops both, starts and stops
# tests/acceptance/hosted_runs/infer.py, and checks by pid that no child process is left.
if(NOT WIN32 AND CALIPER_WITH_BUILDER AND _acceptance_python)
    add_test(NAME caliper_hosted_runs_acceptance COMMAND "${_acceptance_python}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/hosted_runs/driver.py"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/hosted-runs-work")
    set_tests_properties(caliper_hosted_runs_acceptance PROPERTIES LABELS "hosted_runs;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
endif()

# The acceptance test of GPU programs (design/gpu-programs.md): the hidden app with no script, and caliper-mcp as a
# child. tests/acceptance/gpu_programs/driver.py runs tests/acceptance/gpu_programs/transcript.jsonl through the MCP tools: the model runner
# starts tests/gpu_programs/train.py as a managed run, the agent's WGSL programs (the .wgsl files beside it) run in the
# script on its live tensors, the driver captures the scene and image panels, refuses a writable input, stops a
# program over its time limit, drives a toggle bound to an intervention, and compares the SHA-256 of the app,
# caliper-mcp and the Python package before and after. The producer module
# and the compiler library need CALIPER_BUILD_PYTHON=ON and CALIPER_WGSL_FROM_SOURCE=ON (or a prebuilt library), and
# the built modules in python/caliper. It uses the Python of the instrument acceptance test
# (CALIPER_ACCEPTANCE_PYTHON).
if(NOT WIN32 AND CALIPER_WITH_BUILDER AND _acceptance_python)
    add_test(NAME caliper_gpu_programs_acceptance COMMAND "${_acceptance_python}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/gpu_programs/driver.py"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/gpu-programs-work"
        --capture-dir "${CMAKE_CURRENT_BINARY_DIR}/gpu-programs-captures")
    set_tests_properties(caliper_gpu_programs_acceptance PROPERTIES LABELS "gpu_programs;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
endif()

# The path of a piece with both halves (design/programmable-graphics.md): the hidden app and caliper-mcp as above,
# with the training script of the GPU programs test. tests/acceptance/piece_path/driver.py writes a workspace piece, creates its
# instance in a scene panel, and checks that the script runs its derive pass on the live weight, that program_read
# gives the published elements from the app's step history, that the draw half draws them, and that selection_set
# marks a picked item.
if(NOT WIN32 AND CALIPER_WITH_BUILDER AND _acceptance_python)
    add_test(NAME caliper_piece_path_acceptance COMMAND "${_acceptance_python}" "${CMAKE_CURRENT_SOURCE_DIR}/acceptance/piece_path/driver.py"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/piece-path-work"
        --capture-dir "${CMAKE_CURRENT_BINARY_DIR}/piece-path-captures")
    set_tests_properties(caliper_piece_path_acceptance PROPERTIES LABELS "pieces;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
endif()

# The MNIST agent instrument and first-layer filter intervention acceptance test: drives the hidden
# app through caliper-mcp on sdk/python/caliper/examples/mnist.py, builds a GPU confusion matrix heatmap and a
# paginated misclassified digits scene (image_grid@1), switches off one first-layer conv1 filter
# through caliper.watch's published intervention points, verifies per-digit accuracy shifts and
# recovers on clear, and saves visible-size before/after captures.
if(NOT WIN32 AND CALIPER_WITH_BUILDER AND _acceptance_python)
    add_test(NAME caliper_mnist_agent_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/agent_instrument.py"
        "${CMAKE_CURRENT_BINARY_DIR}/mnist-agent-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/mnist-agent-work" --ctest)
    set_tests_properties(caliper_mnist_agent_acceptance PROPERTIES LABELS "mnist;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_mnist_ui_piece_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/piece_interface_instrument.py"
        "${CMAKE_CURRENT_BINARY_DIR}/mnist-ui-piece-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/mnist-ui-piece-work" --ctest)
    set_tests_properties(caliper_mnist_ui_piece_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_class_separation_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/class_separation_instrument.py"
        "${CMAKE_CURRENT_BINARY_DIR}/class-separation-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/class-separation-work" --ctest)
    set_tests_properties(caliper_class_separation_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    # Two real runs, one of 4,400 steps.
    add_test(NAME caliper_chart_history_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/chart_history.py"
        "${CMAKE_CURRENT_BINARY_DIR}/chart-history-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/chart-history-work" --ctest)
    set_tests_properties(caliper_chart_history_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_automatic_launch_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/interface/automatic_launch.py"
        "$<TARGET_FILE:caliper>" "$<TARGET_FILE:caliper-mcp>")
    set_tests_properties(caliper_automatic_launch_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_demo_run_again_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/demo_run_again.py"
        "${CMAKE_CURRENT_BINARY_DIR}/demo-run-again-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/demo-run-again-work" --ctest)
    set_tests_properties(caliper_demo_run_again_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_browser_run_again_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/demo_run_again.py"
        "${CMAKE_CURRENT_BINARY_DIR}/browser-run-again-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/browser-run-again-work" --ctest --browser)
    set_tests_properties(caliper_browser_run_again_acceptance PROPERTIES LABELS "mnist;ui;web;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_finished_stock_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/finished_stock.py"
        "${CMAKE_CURRENT_BINARY_DIR}/finished-stock-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>"
        --work "${CMAKE_CURRENT_BINARY_DIR}/finished-stock-work" --ctest)
    set_tests_properties(caliper_finished_stock_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    add_test(NAME caliper_finished_stock_early_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/finished_stock.py"
        "${CMAKE_CURRENT_BINARY_DIR}/finished-stock-early-captures"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>"
        --work "${CMAKE_CURRENT_BINARY_DIR}/finished-stock-early-work" --early-finish --ctest)
    set_tests_properties(caliper_finished_stock_early_acceptance PROPERTIES LABELS "mnist;ui;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    # The M17 demo script (docs/builder/saved-instruments.md): a copy of Class Separation with a hand
    # edit and two agent turns, undo history across a clean SIGTERM restart, save, rename and remove,
    # and the C++ MNIST instrument in its own host process ended from outside.
    add_test(NAME caliper_m17_demo_acceptance COMMAND "${_acceptance_python}"
        "${CMAKE_SOURCE_DIR}/tests/acceptance/m17_demo.py"
        --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" --python "${_acceptance_python}"
        --work "${CMAKE_CURRENT_BINARY_DIR}/m17-demo-work" --instruments "${CMAKE_BINARY_DIR}/instruments")
    set_tests_properties(caliper_m17_demo_acceptance PROPERTIES LABELS "mnist;acceptance" TIMEOUT 0
        SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")

    # The packaged-app acceptance builds no wheel: it runs only when the cache names a staged Caliper.app
    # with its wheel, or a prebuilt wheel to stage beside the build's Caliper.app.
    set(CALIPER_PACKAGED_STAGED "" CACHE PATH "A staged Caliper.app that holds its caliper wheel, for the packaged-app acceptance")
    set(CALIPER_PACKAGED_WHEEL "" CACHE FILEPATH "A prebuilt caliper wheel for the packaged-app acceptance")
    if(APPLE AND CALIPER_PACKAGED_STAGED)
        add_test(NAME caliper_stroke_evidence_live_pen_acceptance COMMAND "${_acceptance_python}" -B
            "${CMAKE_SOURCE_DIR}/tests/acceptance/stroke_evidence_live_pen.py"
            "${CMAKE_CURRENT_BINARY_DIR}/stroke-live-captures"
            --staged "${CALIPER_PACKAGED_STAGED}"
            --work "${CMAKE_CURRENT_BINARY_DIR}/stroke-live-work" --ctest)
        set_tests_properties(caliper_stroke_evidence_live_pen_acceptance PROPERTIES
            LABELS "mnist;ui;acceptance;packaged" RESOURCE_LOCK "gpu;mnist" SKIP_RETURN_CODE 77 TIMEOUT 0)
    endif()
    if(CALIPER_PACKAGED_STAGED)
        set(_eval_reply_package --staged "${CALIPER_PACKAGED_STAGED}")
    elseif(CALIPER_PACKAGED_WHEEL)
        set(_eval_reply_package --wheel "${CALIPER_PACKAGED_WHEEL}")
    else()
        set(_eval_reply_package "")
    endif()
    if(_eval_reply_package)
        add_test(NAME caliper_eval_reply_acceptance COMMAND "${_acceptance_python}"
            "${CMAKE_SOURCE_DIR}/tests/acceptance/eval_reply.py"
            "${CMAKE_CURRENT_BINARY_DIR}/eval-reply-captures"
            --app "$<TARGET_FILE:caliper>" --mcp "$<TARGET_FILE:caliper-mcp>" ${_eval_reply_package}
            --work "${CMAKE_CURRENT_BINARY_DIR}/eval-reply-work" --ctest)
        set_tests_properties(caliper_eval_reply_acceptance PROPERTIES LABELS "mnist;ui;acceptance;packaged" TIMEOUT 0
            SKIP_RETURN_CODE 77 RESOURCE_LOCK "gpu;mnist")
    endif()
endif()

if(TARGET mnist_train)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(_mnist_smoke_have_embed OFF)
        if((APPLE OR WIN32) AND TARGET Caliper::Embed)
            set(_mnist_smoke_have_embed ON)
        endif()
        set(_mnist_smoke_apple OFF)
        if(APPLE)
            set(_mnist_smoke_apple ON)
        endif()
        add_test(NAME caliper_mnist_cpp_smoke COMMAND "${CMAKE_COMMAND}"
            "-DEXE=$<TARGET_FILE:mnist_train>"
            "-DDATA_DIR=${CMAKE_BINARY_DIR}/mnist_cpp_smoke_data"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/mnist-cpp-smoke-work"
            "-DPYTHON=${Python3_EXECUTABLE}"
            "-DHAVE_EMBED=${_mnist_smoke_have_embed}"
            "-DAPPLE=${_mnist_smoke_apple}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/commands/mnist_cpp_smoke.cmake")
        set_tests_properties(caliper_mnist_cpp_smoke PROPERTIES
            LABELS "cpp;mnist;torch"
            TIMEOUT 0
            RUN_SERIAL TRUE
            RESOURCE_LOCK "gpu")
    endif()
endif()

# The tests of programmable graphics (design/programmable-graphics.md), each
# in its own folder with its own CMakeLists.txt once it exists: the acceptance
# test, the match of points@1 with the built-in draw, and the pixel
# comparison of the app and the browser module.
foreach(_caliper_pg_dir acceptance/programmable_graphics interface/points_match
        interface/draw_parity interface/surface_match interface/lines_match
        interface/arrows_match interface/path_match interface/image_match
        interface/depth_match interface/segmentation_match interface/boxes_match
        interface/mesh_match interface/frustum_match interface/interp_pieces)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_caliper_pg_dir}/CMakeLists.txt")
        # Browser tests read parity data from the original build folders.
        get_filename_component(_caliper_pg_build "${_caliper_pg_dir}" NAME)
        add_subdirectory("${_caliper_pg_dir}" "${_caliper_pg_build}")
    endif()
endforeach()

# Both suites draw the start screen with the same clock and desktop services.
# Compile the shared fixture and its image decoder once for both executables.
add_library(caliper_landing_test_support OBJECT support/test_main.cpp ${CALIPER_LANDING_SOURCES})
target_include_directories(caliper_landing_test_support PRIVATE ${THIRD_PARTY_DIR}/stb)
target_link_libraries(caliper_landing_test_support PUBLIC
    caliper_test_support caliper_shortcuts caliper_demo_workspace caliper_desktop_settings libcaliper)
# Compile the shared page sources in the same C++20 mode as Caliper App.
target_compile_features(caliper_landing_test_support PUBLIC cxx_std_20)

add_executable(caliper_demo_workspace_tests commands/test_demo_workspace.cpp)
target_compile_definitions(caliper_demo_workspace_tests PRIVATE
    CALIPER_TEST_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
if(UNIX)
    target_include_directories(caliper_demo_workspace_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
    target_sources(caliper_demo_workspace_tests PRIVATE ../src/app/shell/tests/platform/test_demo_posix.cpp)
endif()

add_executable(caliper_pages_tests
    ../src/app/pages/tests/test_demo_feature_guidance.cpp
    ../src/app/pages/tests/test_landing_filter.cpp
    ../src/app/pages/tests/test_recent_workspaces.cpp
    ../src/app/pages/tests/platform/test_recent_${_recent_api}.cpp
    ../src/app/pages/tests/test_event_log.cpp)

foreach(target IN ITEMS caliper_demo_workspace_tests caliper_pages_tests)
    target_link_libraries(${target} PRIVATE caliper_landing_test_support caliper_test_run_marker)
    add_test(NAME ${target} COMMAND ${target})
    # Both unit suites draw the landing page. Its status bar queries the device.
    # Each suite has private data and runs to completion without a deadline.
    set_tests_properties(${target} PROPERTIES
        LABELS "unit;landing"
        TIMEOUT 0
        RESOURCE_LOCK gpu
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/${target}")
    caliper_headless_test(${target})
endforeach()
# The page cases belong to one module. The demo commands also exercise the shell.
set_property(TEST caliper_pages_tests APPEND PROPERTY LABELS module)

# caliper_cpp_install: install the unified Caliper C++ package (`--component cpp`)
# alone into an isolated prefix, verify its layout and relocatability, and build
# and run standalone out-of-tree consumers for Caliper::Caliper (`sending_only`)
# and Caliper::Embed (`with_embed`, on macOS and Windows).
set(CALIPER_CPP_PROBE_DIR "${CMAKE_BINARY_DIR}/cpp-probe" CACHE PATH
    "Work folder of the caliper_cpp_install test")
if((APPLE OR WIN32) AND TARGET caliper_embed)
    set(_cpp_probe_with_embed ON)
else()
    set(_cpp_probe_with_embed OFF)
endif()
set(_cpp_probe_extra "")
if(APPLE)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        list(APPEND _cpp_probe_extra "-DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND _cpp_probe_extra "-DMACOS_MIN=${CMAKE_OSX_DEPLOYMENT_TARGET}")
    else()
        list(APPEND _cpp_probe_extra "-DMACOS_MIN=14.0")
    endif()
endif()
add_test(NAME caliper_cpp_install COMMAND "${CMAKE_COMMAND}"
    "-DCALIPER_BUILD_DIR=${CMAKE_BINARY_DIR}"
    "-DCALIPER_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
    "-DWORK_DIR=${CALIPER_CPP_PROBE_DIR}"
    "-DEXPECT_VERSION=${CALIPER_VERSION_CPP_PACKAGE}"
    "-DGENERATOR=${CMAKE_GENERATOR}"
    "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
    "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
    "-DBUILD_TYPE=$<CONFIG>"
    "-DEXE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
    "-DWITH_EMBED=${_cpp_probe_with_embed}"
    ${_cpp_probe_extra}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/install/cpp_install/run.cmake")
set_tests_properties(caliper_cpp_install PROPERTIES LABELS "cpp;install" TIMEOUT 0
    RESOURCE_LOCK "cmake_install;gpu"
    SKIP_REGULAR_EXPRESSION "headless run skipped: no GPU")
unset(_cpp_probe_with_embed)
unset(_cpp_probe_extra)

foreach(_mixed_test caliper_ui_tests caliper_ui_soak_tests)
    caliper_long_cases(${_mixed_test})
endforeach()
# Each long case of the two graphics programs draws with the library pieces.
if(TARGET caliper_gfx_views_tests)
    caliper_long_cases(caliper_gfx_views_tests)
endif()

if(NOT CALIPER_WITH_BUILDER AND (APPLE OR WIN32))
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        # Only the Mac recent list uses flock on the data directory.
        if(APPLE)
            set(_project_probe platform/workspace_mac.py)
        else()
            set(_project_probe test_no_builder_workspace.py)
        endif()
        add_test(NAME caliper_no_builder_project
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/install/${_project_probe} $<TARGET_FILE:caliper>)
        set_tests_properties(caliper_no_builder_project PROPERTIES LABELS "landing" TIMEOUT 0 RESOURCE_LOCK gpu
            SKIP_REGULAR_EXPRESSION "run skipped: no GPU")
    endif()
endif()
