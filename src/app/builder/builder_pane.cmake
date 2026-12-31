# The WYSIWYG builder pane (src/app/builder/builder_pane.h,
# design/builder-pane.md), included from the top-level CMakeLists.txt after
# the blueprint runtime. Built only with CALIPER_WITH_BUILDER.
#
#   caliper_builder_pane       the pane's state and gestures over a session, its
#                              regions and drop targets as plain rectangles,
#                              its pure helpers and its ImGui side
#   caliper-builder-shot       a development tool, not installed: the pane
#                              driven through its own input on an offscreen
#                              canvas, building the three-panel dashboard by
#                              hand, with a PNG at each named step
#   caliper_builder_pane_tests ctest caliper_builder_pane (headless) and
#                              caliper_builder_pane_gpu (caliper-builder-shot
#                              as a process)
if(NOT TARGET caliper_blueprint_runtime)
    return()
endif()

set(_pane_dir ${CMAKE_SOURCE_DIR}/src/app/builder)

add_library(caliper_imnodes STATIC EXCLUDE_FROM_ALL
    ${CMAKE_SOURCE_DIR}/third_party/imnodes/imnodes.cpp)
target_compile_definitions(caliper_imnodes PRIVATE IMGUI_DEFINE_MATH_OPERATORS)
target_include_directories(caliper_imnodes PUBLIC ${CMAKE_SOURCE_DIR}/third_party/imnodes)
target_link_libraries(caliper_imnodes PUBLIC imgui)
set_target_properties(caliper_imnodes PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_imnodes PRIVATE -Wall -Wextra)
endif()

add_library(caliper_builder_pane STATIC
    ${_pane_dir}/builder_port.cpp
    ${_pane_dir}/session_builder_port.cpp
    ${_pane_dir}/builder_sources.cpp
    ${_pane_dir}/builder_plan.cpp
    ${_pane_dir}/builder_option_value.cpp
    ${_pane_dir}/builder_controls.cpp
    ${_pane_dir}/builder_fields.cpp
    ${_pane_dir}/builder_gesture.cpp
    ${_pane_dir}/builder_items.cpp
    ${_pane_dir}/builder_inputs.cpp
    ${_pane_dir}/builder_selection.cpp
    ${_pane_dir}/builder_piece_list.cpp
    ${_pane_dir}/builder_piece_dialog.cpp
    ${_pane_dir}/builder_piece_dialog_draw.cpp
    ${_pane_dir}/builder_import.cpp
    ${_pane_dir}/builder_save.cpp
    ${_pane_dir}/builder_draft.cpp
    ${_pane_dir}/builder_bindings.cpp
    ${_pane_dir}/builder_transforms.cpp
    ${_pane_dir}/builder_drop.cpp
    ${_pane_dir}/builder_properties.cpp
    ${_pane_dir}/node_editor_selection.cpp
    ${_pane_dir}/builder_graph_live.cpp
    ${_pane_dir}/builder_canvas_input.cpp
    ${_pane_dir}/builder_graph_view.cpp
    ${_pane_dir}/builder_page_bar.cpp
    ${_pane_dir}/builder_palette.cpp
    ${_pane_dir}/builder_inspector.cpp
    ${_pane_dir}/builder_text_strip.cpp
    ${_pane_dir}/builder_pane.cpp
    ${_pane_dir}/builder_pane_draw.cpp
    ${_pane_dir}/builder_graph.cpp
    ${_pane_dir}/builder_pane_pieces.cpp
    ${_pane_dir}/builder_pane_edits.cpp
    ${_pane_dir}/builder_pane_layout.cpp
    ${_pane_dir}/node_editor_model.cpp
    ${_pane_dir}/node_editor_layout.cpp
    ${_pane_dir}/node_editor_edit.cpp
    ${_pane_dir}/node_editor_live.cpp
    ${_pane_dir}/node_editor_draw.cpp)
target_include_directories(caliper_builder_pane PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_builder_pane PUBLIC caliper_blueprint_runtime caliper_builder_session)
target_link_libraries(caliper_builder_pane PUBLIC caliper_shortcuts)
target_link_libraries(caliper_builder_pane PRIVATE caliper_imnodes)
set_target_properties(caliper_builder_pane PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_builder_pane PRIVATE -Wall -Wextra)
endif()

# The blueprint page's layout (blueprint_page_layout.h), which sizes build mode's
# columns as the side chat sizes its own, and the app's links: the caliper
# target compiles blueprint_page.cpp itself.
if(TARGET caliper_side_chat)
    add_library(caliper_blueprint_page_layout STATIC ${_pane_dir}/blueprint_page_layout.cpp)
    target_include_directories(caliper_blueprint_page_layout PUBLIC ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(caliper_blueprint_page_layout PUBLIC caliper_builder_pane caliper_side_chat)
    set_target_properties(caliper_blueprint_page_layout PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(TARGET caliper)
        target_link_libraries(caliper PRIVATE caliper_blueprint_page_layout)
    endif()
endif()
if(TARGET caliper)
    target_link_libraries(caliper PRIVATE caliper_builder_pane)
endif()

add_executable(caliper-builder-shot ${_pane_dir}/builder_shot_main.cpp)
target_link_libraries(caliper-builder-shot PRIVATE caliper_builder_pane)
set_target_properties(caliper-builder-shot PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
caliper_blueprint_runtime_fonts(caliper-builder-shot)

if(BUILD_TESTS AND TARGET doctest::doctest)
    add_executable(caliper_builder_pane_tests
        ${_pane_dir}/tests/test_main.cpp
        ${_pane_dir}/tests/test_builder_port.cpp
        ${_pane_dir}/tests/test_session_builder_port.cpp
        ${_pane_dir}/tests/test_builder_sources.cpp
        ${_pane_dir}/tests/test_builder_plan.cpp
        ${_pane_dir}/tests/test_builder_option_value.cpp
        ${_pane_dir}/tests/test_builder_controls.cpp
        ${_pane_dir}/tests/test_builder_fields.cpp
        ${_pane_dir}/tests/test_builder_gesture.cpp
        ${_pane_dir}/tests/test_builder_items.cpp
        ${_pane_dir}/tests/test_builder_inputs.cpp
        ${_pane_dir}/tests/test_builder_selection.cpp
        ${_pane_dir}/tests/test_builder_pane_pieces.cpp
        ${_pane_dir}/tests/test_builder_piece_list.cpp
        ${_pane_dir}/tests/test_builder_piece_dialog.cpp
        ${_pane_dir}/tests/test_builder_piece_dialog_draw.cpp
        ${_pane_dir}/tests/test_builder_import.cpp
        ${_pane_dir}/tests/test_builder_save.cpp
        ${_pane_dir}/tests/test_builder_draft.cpp
        ${_pane_dir}/tests/test_builder_bindings.cpp
        ${_pane_dir}/tests/test_builder_transforms.cpp
        ${_pane_dir}/tests/test_builder_drop.cpp
        ${_pane_dir}/tests/test_builder_properties.cpp
        ${_pane_dir}/tests/test_node_editor_selection.cpp
        ${_pane_dir}/tests/test_builder_graph.cpp
        ${_pane_dir}/tests/test_builder_graph_live.cpp
        ${_pane_dir}/tests/test_builder_canvas_input.cpp
        ${_pane_dir}/tests/test_builder_graph_view.cpp
        ${_pane_dir}/tests/test_builder_page_bar.cpp
        ${_pane_dir}/tests/test_builder_palette.cpp
        ${_pane_dir}/tests/test_builder_inspector.cpp
        ${_pane_dir}/tests/test_builder_text_strip.cpp
        ${_pane_dir}/tests/test_builder_pane_draw.cpp
        ${_pane_dir}/tests/test_builder_pane.cpp
        ${_pane_dir}/tests/test_builder_pane_update.cpp
        ${_pane_dir}/tests/test_builder_pane_layout.cpp
        ${_pane_dir}/tests/test_builder_text.cpp
        ${_pane_dir}/tests/test_builder_shot.cpp)
    # caliper_catalog_providers (added later, with the same session library):
    # the metrics of a real MetricsStore in Sources, grouped by run.
    target_link_libraries(caliper_builder_pane_tests PRIVATE caliper_demo_workspace caliper_builder_pane caliper_test_support caliper_builder_duckdb
        caliper_builder_acp caliper_widget_surface caliper_catalog_providers)
    if(TARGET caliper_blueprint_page_layout)
        target_sources(caliper_builder_pane_tests PRIVATE
            ${_pane_dir}/tests/test_blueprint_field_commit.cpp
            ${_pane_dir}/tests/test_blueprint_page_capture.cpp
            ${_pane_dir}/tests/test_blueprint_page_jobs.cpp
            ${_pane_dir}/tests/test_blueprint_page_layout.cpp
            ${_pane_dir}/tests/test_blueprint_page_open.cpp
            ${_pane_dir}/tests/test_blueprint_page_press.cpp
            ${_pane_dir}/tests/test_blueprint_panel_frames.cpp
            ${_pane_dir}/tests/test_blueprint_run_status.cpp
            ${_pane_dir}/tests/test_blueprint_stroke_input.cpp
            ${_pane_dir}/tests/test_blueprint_tab_save.cpp
            ${_pane_dir}/tests/test_blueprint_ui_driver.cpp
            ${_pane_dir}/tests/test_blueprint_unread_tabs.cpp
            ${_pane_dir}/tests/test_demo_navigation.cpp
            ${_pane_dir}/tests/test_instrument_actions.cpp
            ${_pane_dir}/tests/test_instrument_guide_cover.cpp
            ${_pane_dir}/tests/test_panel_evaluation.cpp
            ${CMAKE_SOURCE_DIR}/src/app/pages/tests/test_page_capture.cpp
            ${CMAKE_SOURCE_DIR}/tests/support/builder/page_session.cpp
            ${CMAKE_SOURCE_DIR}/tests/support/headless_page_ui.cpp
            ${_pane_dir}/blueprint_page.cpp
            ${_pane_dir}/app_session.cpp
            ${_pane_dir}/chat_pane.cpp
            ${CMAKE_SOURCE_DIR}/src/runtime/loading/workspace_loading.cpp
            ${CMAKE_SOURCE_DIR}/src/app/pages/landing_observations.cpp
            ${CMAKE_SOURCE_DIR}/src/app/pages/workspace_tabs.cpp
            ${_pane_dir}/instrument_actions.cpp
            ${_pane_dir}/save_prompt.cpp
            ${_pane_dir}/save_prompt_view.cpp
            ${_pane_dir}/demo_navigation.cpp
            ${_pane_dir}/tests/test_save_prompt.cpp
            ${_pane_dir}/tests/test_save_prompt_view.cpp
            ${CMAKE_SOURCE_DIR}/src/app/pages/instrument_page.cpp)
        target_link_libraries(caliper_builder_pane_tests PRIVATE caliper_blueprint_page_layout caliper_api_session
            caliper_runs_panel)
        caliper_blueprint_runtime_fonts(caliper_builder_pane_tests)
    endif()
    if(TARGET caliper AND NOT WIN32)
        # Exercise Open in browser with the app API. Its info endpoint uses the CLI.
        target_sources(caliper_builder_pane_tests PRIVATE ${_pane_dir}/tests/test_builder_app.cpp
            ${_pane_dir}/tests/test_chromeless_blueprint.cpp
            ${CMAKE_SOURCE_DIR}/src/app/api/app_api.cpp)
        target_link_libraries(caliper_builder_pane_tests PRIVATE caliper_browser caliper_blueprint_page caliper_cli)
        if(APPLE)
            target_sources(caliper_builder_pane_tests PRIVATE ${_pane_dir}/tests/platform/test_opener_mac.cpp)
            target_link_libraries(caliper_builder_pane_tests PRIVATE "-framework CoreServices")
        endif()
        add_dependencies(caliper_builder_pane_tests caliper)
    endif()
    target_include_directories(caliper_builder_pane_tests PRIVATE ${THIRD_PARTY_DIR}/stb
        ${CMAKE_SOURCE_DIR}/tests
        ${CMAKE_SOURCE_DIR}/src/runtime/blueprint_runtime/tests)
    target_compile_definitions(caliper_builder_pane_tests PRIVATE
        CALIPER_BLUEPRINT_FIXTURES="${CMAKE_SOURCE_DIR}/src/core/blueprint/tests/fixtures"
        CALIPER_BLUEPRINT_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/builder-pane-test-tmp"
        CALIPER_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/examples"
        CALIPER_BUILDER_SHOT_EXE="$<TARGET_FILE:caliper-builder-shot>")
    set_target_properties(caliper_builder_pane_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_builder_pane_tests caliper-builder-shot)
    # Headless: the pane's state and every gesture over a real session, the
    # drop targets, the blueprint text both ways, the regions and the file drop.
    add_test(NAME caliper_builder_pane COMMAND caliper_builder_pane_tests --test-suite-exclude=gpu,app,components)
    add_test(NAME caliper_builder_components COMMAND caliper_builder_pane_tests --test-suite=components)
    # Offscreen: caliper-builder-shot builds the dashboard by hand as a process.
    add_test(NAME caliper_builder_pane_gpu COMMAND caliper_builder_pane_tests --test-suite=gpu)
    set_tests_properties(caliper_builder_pane caliper_builder_components caliper_builder_pane_gpu PROPERTIES LABELS "builder;builder_pane" TIMEOUT 0)
    set_tests_properties(caliper_builder_pane_gpu PROPERTIES RESOURCE_LOCK gpu SKIP_RETURN_CODE 77)
    set_tests_properties(caliper_builder_pane caliper_builder_pane_gpu PROPERTIES
        ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_builder_pane")
    # One case reads the process list of the Mac.
    caliper_headless_test(caliper_builder_pane_tests KEEP_MAC TESTS caliper_builder_pane)
    caliper_headless_test(caliper_builder_pane_tests KEEP_PROGRAM TESTS caliper_builder_components)
    # Workspace changes, browser access and API commands in the hidden app.
    if(TARGET caliper AND NOT WIN32)
        add_test(NAME caliper_builder_app COMMAND caliper_builder_pane_tests --test-suite=app)
        set_tests_properties(caliper_builder_app PROPERTIES LABELS "builder;builder_pane;cli" TIMEOUT 0 COST 26
            RESOURCE_LOCK gpu ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;${CALIPER_ENV_TEST_CALIPER_EXE}=$<TARGET_FILE:caliper>"
            # gpu_skip.h reserves 77 for device skips without failures. A text match can hide a failure.
            SKIP_RETURN_CODE 77)
    endif()

    add_executable(caliper_node_editor_tests
        ${_pane_dir}/tests/test_main.cpp
        ${_pane_dir}/tests/test_node_editor.cpp
        ${_pane_dir}/tests/test_builder_labels.cpp
        ${_pane_dir}/tests/test_node_editor_navigation.cpp
        ${_pane_dir}/tests/test_node_editor_projection.cpp
        ${_pane_dir}/tests/test_node_editor_edits.cpp
        ${_pane_dir}/tests/test_node_editor_layout.cpp
        ${_pane_dir}/tests/test_node_editor_model.cpp
        ${_pane_dir}/tests/test_node_editor_live.cpp)
    target_link_libraries(caliper_node_editor_tests PRIVATE caliper_builder_pane caliper_imnodes caliper_test_support
        caliper_builder_duckdb)
    target_include_directories(caliper_node_editor_tests PRIVATE ${THIRD_PARTY_DIR}/stb
        ${CMAKE_SOURCE_DIR}/tests)
    target_compile_definitions(caliper_node_editor_tests PRIVATE
        CALIPER_BLUEPRINT_FIXTURES="${CMAKE_SOURCE_DIR}/src/core/blueprint/tests/fixtures"
        CALIPER_MNIST_DIR="${CMAKE_SOURCE_DIR}/examples/mnist"
        CALIPER_MNIST_INSTRUMENTS="${CMAKE_SOURCE_DIR}/examples/mnist/instruments"
        CALIPER_NODE_EDITOR_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/node-editor-test-tmp")
    set_target_properties(caliper_node_editor_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(NOT MSVC)
        target_compile_options(caliper_node_editor_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME caliper_node_editor COMMAND caliper_node_editor_tests)
    set_tests_properties(caliper_node_editor PROPERTIES LABELS "builder;builder_pane;node_editor" TIMEOUT 0
        ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_node_editor")
    caliper_headless_test(caliper_node_editor_tests TESTS caliper_node_editor)

    if(NOT WIN32 AND TARGET caliper AND TARGET caliper-mcp)
        set(_node_editor_python "${CALIPER_ACCEPTANCE_PYTHON}")
        if(NOT _node_editor_python AND CALIPER_BUILDER_TEST_PYTHON)
            set(_node_editor_python "${CALIPER_BUILDER_TEST_PYTHON}")
        endif()
        if(NOT _node_editor_python)
            find_package(Python3 COMPONENTS Interpreter QUIET)
            if(Python3_FOUND)
                set(_node_editor_python "${Python3_EXECUTABLE}")
            endif()
        endif()
        if(_node_editor_python)
            add_test(NAME caliper_node_editor_mnist_acceptance
                COMMAND "${_node_editor_python}"
                    "${_pane_dir}/tests/node_editor_mnist_acceptance.py"
                    "${CMAKE_CURRENT_BINARY_DIR}/node-editor-mnist-captures"
                    --app "$<TARGET_FILE:caliper>"
                    --mcp "$<TARGET_FILE:caliper-mcp>"
                    --python "${_node_editor_python}"
                    --work "${CMAKE_CURRENT_BINARY_DIR}/node-editor-mnist-work"
                    --ctest)
            set_tests_properties(caliper_node_editor_mnist_acceptance PROPERTIES
                LABELS "mnist;builder_pane;node_editor;acceptance"
                TIMEOUT 0
                SKIP_RETURN_CODE 77
                RESOURCE_LOCK "gpu;mnist")
        endif()
    endif()
endif()
