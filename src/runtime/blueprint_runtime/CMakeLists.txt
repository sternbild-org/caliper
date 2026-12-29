# The blueprint runtime (src/runtime/blueprint_runtime, design/blueprint-format.md): it draws the
# panels of a blueprint natively in the app's look from the data the builder
# session resolves. Built only with CALIPER_WITH_BUILDER, since it reads blueprints
# and resolved data through the builder's libraries.
#
#   caliper_blueprint_runtime     the layout, the prepared data, the drawing, the
#                            offscreen canvas and panel.render
#   caliper-blueprint-shot        a development tool, not installed: a blueprint drawn
#                            into an offscreen canvas and written as a PNG
#   caliper_blueprint_runtime_tests   ctest caliper_blueprint_runtime (headless) and
#                            caliper_blueprint_runtime_gpu, caliper_blueprint_runtime_gpu_gallery,
#                            and caliper_blueprint_runtime_gpu_exemplars (offscreen canvas)
if(NOT TARGET caliper_builder_session)
    message(STATUS "caliper_blueprint_runtime: the builder session is not built; the blueprint runtime is skipped")
    return()
endif()

# caliper_sternbild_ui, the house style and fonts (src/runtime/ui) that the
# runtime draws with, is defined in the root CMakeLists.txt beside the caliper
# executable, which links the same library.
add_library(caliper_blueprint_runtime STATIC
    ${CALIPER_PAGE_SOURCES}
    stroke_evidence.cpp
    blueprint_session_source.cpp
    blueprint_source_diagnosis.cpp
    blueprint_link_deps.cpp
    blueprint_probe_data.cpp
    blueprint_replay_source.cpp
    blueprint_scene_shot.cpp
    blueprint_check_result.cpp
    blueprint_replay.cpp
    blueprint_check.cpp
    blueprint_offscreen_canvas.cpp
    blueprint_offscreen.cpp
    ${CALIPER_UI_SCENE_SOURCES})
target_include_directories(caliper_blueprint_runtime PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_blueprint_runtime
    PUBLIC caliper_builder_session libcaliper caliper_sternbild_ui caliper_ui_imgui
    PRIVATE caliper_audio_engine)
set_target_properties(caliper_blueprint_runtime PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_blueprint_runtime PRIVATE -Wall -Wextra)
endif()

# The house fonts beside a binary that draws text, as the caliper executable
# has them (sternbild_fonts.cpp looks in <exe dir>/assets/fonts). Several
# binaries share one folder, and two copies into one folder at once fail in a
# parallel build, so each folder is copied into by one step only: a binary
# beside the caliper executable depends on it, whose own post-build step
# copies the fonts there; a binary in another folder depends on one copy
# target for that folder.
function(caliper_blueprint_runtime_fonts target)
    get_target_property(_dir ${target} BINARY_DIR)
    if(_dir STREQUAL CMAKE_BINARY_DIR)
        add_dependencies(${target} caliper)
        return()
    endif()
    string(MD5 _hash "${_dir}")
    set(_copy caliper_house_fonts_${_hash})
    if(NOT TARGET ${_copy})
        get_target_property(_fonts_dir sternbild::tokens STERNBILD_FONTS_DIR)
        add_custom_target(${_copy}
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${_fonts_dir}" "${_dir}/assets/fonts"
            COMMENT "Copying house fonts to ${_dir}")
    endif()
    add_dependencies(${target} ${_copy})
endfunction()

add_executable(caliper-blueprint-shot blueprint_shot_main.cpp)
target_link_libraries(caliper-blueprint-shot PRIVATE caliper_blueprint_runtime tomlplusplus::tomlplusplus)
set_target_properties(caliper-blueprint-shot PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
caliper_blueprint_runtime_fonts(caliper-blueprint-shot)

if(BUILD_TESTS AND TARGET doctest::doctest)
    add_executable(caliper_blueprint_runtime_tests
        tests/test_main.cpp
        tests/test_blueprint_controls.cpp
        tests/test_blueprint_layout.cpp
        tests/test_blueprint_prepare.cpp
        tests/test_panel_snapshot_prepare.cpp
        tests/test_blueprint_mirror.cpp
        tests/test_page_pen.cpp
        tests/test_blueprint_scene.cpp
        tests/test_blueprint_generation.cpp
        tests/test_stroke_evidence.cpp
        tests/test_stroke_watch.cpp
        tests/test_stroke_controller.cpp
        tests/test_stroke_runtime.cpp
        tests/test_stroke_linked_panels.cpp
        tests/test_stroke_model_steps.cpp
        tests/test_digit_canvas.cpp
        tests/test_robustness_live_accuracy.cpp
        tests/test_blueprint_draw.cpp
        tests/test_instrument_draw.cpp
        tests/test_panel_loading.cpp
        tests/test_panel_titles.cpp
        tests/test_panel_frame_model.cpp
        tests/test_blueprint_source_diagnosis.cpp
        tests/test_blueprint_link_deps.cpp
        tests/test_blueprint_probe_data.cpp
        tests/test_blueprint_replay_source.cpp
        tests/test_blueprint_scene_shot.cpp
        tests/test_blueprint_check_result.cpp
        tests/test_blueprint_replay.cpp
        tests/test_blueprint_check.cpp
        tests/test_blueprint_offscreen_canvas.cpp
        tests/test_panel_render.cpp
        tests/test_blueprint_shot.cpp
        tests/test_blueprint_pixels.cpp
        tests/test_blueprint_entities.cpp
        tests/test_program_scene.cpp
        tests/test_scene_camera_input.cpp
        tests/test_panel_commands.cpp
        tests/test_asked_values.cpp
        tests/test_continuous_channel.cpp
        tests/test_live_panel_schedule.cpp
        tests/test_entity_pick.cpp
        tests/test_blueprint_transport.cpp
        tests/test_blueprint_audio.cpp
        tests/test_blueprint_annotations.cpp
        tests/test_annotation_label_picks.cpp
        tests/test_component_kit.cpp
        tests/test_label_layout.cpp
        tests/test_gesture_replay_gallery.cpp
        tests/test_gallery_exemplars.cpp
        tests/test_gallery_motion.cpp
        tests/test_gallery_free_layout.cpp
        tests/test_gallery_unified_draw.cpp
        tests/test_gallery_gestures.cpp
        tests/test_gallery_furniture.cpp
        tests/test_gallery_linked_picks.cpp)
    if(APPLE)
        # Scene and gesture checks borrow the Metal device and queue of the offscreen canvas.
        target_sources(caliper_blueprint_runtime_tests PRIVATE
            tests/platform/scene_mac.cpp
            tests/platform/test_blueprint_scene_mac.cpp
            tests/platform/test_blueprint_shot_mac.cpp
            tests/platform/test_panel_scene_mac.cpp
            tests/platform/test_ui_scene_views_mac.cpp
            tests/platform/test_gallery_loading_gate_mac.cpp
            tests/platform/test_gallery_source_views_mac.cpp
            tests/platform/test_gallery_gpu_marks_mac.cpp)
    else()
        target_sources(caliper_blueprint_runtime_tests PRIVATE tests/platform/scene_unsupported.cpp)
    endif()
    target_link_libraries(caliper_blueprint_runtime_tests PRIVATE
        caliper_blueprint_runtime caliper_test_support caliper_builder_duckdb caliper_subprocess
        caliper_catalog_providers)
    target_include_directories(caliper_blueprint_runtime_tests PRIVATE ${THIRD_PARTY_DIR}/stb ${CMAKE_SOURCE_DIR}/tests)
    target_compile_definitions(caliper_blueprint_runtime_tests PRIVATE
        CALIPER_EXECUTABLE_SUFFIX="${CMAKE_EXECUTABLE_SUFFIX}"
        CALIPER_BLUEPRINT_FIXTURES="${CMAKE_SOURCE_DIR}/src/core/blueprint/tests/fixtures"
        CALIPER_TEST_FIXTURES="${CMAKE_SOURCE_DIR}/tests/support/fixtures"
        CALIPER_GALLERY_DIR="${CMAKE_SOURCE_DIR}/tests/support/gallery"
        CALIPER_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/examples"
        CALIPER_BLUEPRINT_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/test-tmp"
        CALIPER_BLUEPRINT_SHOT_EXE="$<TARGET_FILE:caliper-blueprint-shot>")
    set_target_properties(caliper_blueprint_runtime_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_blueprint_runtime_tests caliper-blueprint-shot)
    caliper_blueprint_runtime_fonts(caliper_blueprint_runtime_tests)
    # Headless: the layout and the prepared data, no GPU.
    add_test(NAME caliper_blueprint_runtime COMMAND caliper_blueprint_runtime_tests --test-suite-exclude=gpu,gpu_long)
    # Offscreen: each primitive drawn and read back, the states, panel.render through a fake host,
    # and caliper-blueprint-shot over a workspace run in three CTest suites. Without a canvas they exit with 77.
    add_test(NAME caliper_blueprint_runtime_gpu
        COMMAND caliper_blueprint_runtime_tests --test-suite=gpu
            --source-file-exclude=*test_gallery_*,*test_gesture_replay_gallery.cpp)
    add_test(NAME caliper_blueprint_runtime_gpu_gallery
        COMMAND caliper_blueprint_runtime_tests --test-suite=gpu
            --source-file=*test_gallery_*,*test_gesture_replay_gallery.cpp
            --source-file-exclude=*test_gallery_exemplars.cpp)
    add_test(NAME caliper_blueprint_runtime_gpu_exemplars
        COMMAND caliper_blueprint_runtime_tests --test-suite=gpu
            --source-file=*test_gallery_exemplars.cpp)
    set_tests_properties(
        caliper_blueprint_runtime
        caliper_blueprint_runtime_gpu
        caliper_blueprint_runtime_gpu_gallery
        caliper_blueprint_runtime_gpu_exemplars
        PROPERTIES LABELS "builder;blueprint_runtime" TIMEOUT 0)
    set_tests_properties(caliper_blueprint_runtime PROPERTIES COST 25 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_blueprint_runtime")
    set_tests_properties(caliper_blueprint_runtime_gpu PROPERTIES RUN_SERIAL TRUE RESOURCE_LOCK gpu SKIP_RETURN_CODE 77 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_blueprint_runtime_gpu")
    set_tests_properties(caliper_blueprint_runtime_gpu_gallery PROPERTIES RUN_SERIAL TRUE RESOURCE_LOCK gpu SKIP_RETURN_CODE 77 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_blueprint_runtime_gpu_gallery")
    set_tests_properties(caliper_blueprint_runtime_gpu_exemplars PROPERTIES RUN_SERIAL TRUE RESOURCE_LOCK gpu SKIP_RETURN_CODE 77 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_blueprint_runtime_gpu_exemplars")
    # The cases with bounds on reference images have the label long.
    add_test(NAME caliper_blueprint_runtime_gpu_long COMMAND caliper_blueprint_runtime_tests --test-suite=gpu_long)
    set_tests_properties(caliper_blueprint_runtime_gpu_long PROPERTIES
        LABELS "builder;blueprint_runtime;long" TIMEOUT 0 RESOURCE_LOCK gpu SKIP_RETURN_CODE 77 ENVIRONMENT
        "CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_blueprint_runtime_gpu_long")
endif()
