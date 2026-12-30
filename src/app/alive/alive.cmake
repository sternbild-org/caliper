# Live interface layer and launch log (src/app/alive/):
#   caliper_alive         the six behavioral live-interface and launch-log modules
#                         plus Sternbild Dear ImGui chrome widgets
#   caliper-alive-shot    offscreen screenshot tool rendering all eight scenarios
#                         as PNGs without opening any visible window
#   caliper_alive_tests   ctest caliper_alive (behavioral unit tests, Python
#                         subprocess integration, and headless ImGui render tests)
#                         and caliper_alive_shot (offscreen GPU capture check)
# The indicators use blueprint panels and the conversation's ACP value types.
if(NOT TARGET caliper_blueprint_runtime OR NOT TARGET caliper_builder_acp)
    return()
endif()

set(_alive_dir ${CMAKE_SOURCE_DIR}/src/app/alive)
add_library(caliper_alive STATIC
    ${_alive_dir}/freshness.cpp
    ${_alive_dir}/tab_activity.cpp
    ${_alive_dir}/agent_presence.cpp
    ${_alive_dir}/connection_pill.cpp
    ${_alive_dir}/load_log.cpp
    ${_alive_dir}/reason_line.cpp
    ${_alive_dir}/alive_ui.cpp
    ${_alive_dir}/alive_host.cpp)
if(APPLE)
    target_sources(caliper_alive PRIVATE ${_alive_dir}/platform/device_names_mac.cpp)
else()
    target_sources(caliper_alive PRIVATE ${_alive_dir}/platform/device_names_desktop.cpp)
endif()
target_include_directories(caliper_alive PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(caliper_alive PUBLIC CALIPER_WITH_ALIVE=1)
target_link_libraries(caliper_alive PUBLIC caliper_blueprint_runtime caliper_builder_acp caliper_builder_session
    caliper_catalog_providers)
set_target_properties(caliper_alive PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_alive PRIVATE -Wall -Wextra)
endif()

if(NOT WIN32)
    add_executable(caliper-alive-shot ${_alive_dir}/alive_shot_main.cpp)
    target_link_libraries(caliper-alive-shot PRIVATE caliper_alive)
    set_target_properties(caliper-alive-shot PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    caliper_blueprint_runtime_fonts(caliper-alive-shot)
endif()

if(BUILD_TESTS AND TARGET doctest::doctest)
    set(_alive_python "${CALIPER_ACCEPTANCE_PYTHON}")
    if(NOT _alive_python)
        set(_alive_python "${CALIPER_BUILDER_TEST_PYTHON}")
    endif()
    add_executable(caliper_alive_tests
        ${_alive_dir}/tests/test_agent_presence.cpp
        ${_alive_dir}/tests/test_alive.cpp
        ${_alive_dir}/tests/test_alive_connection.cpp
        ${_alive_dir}/tests/test_alive_launch.cpp
        ${_alive_dir}/tests/test_alive_session.cpp
        ${_alive_dir}/tests/test_alive_tabs.cpp
        ${_alive_dir}/tests/test_alive_widgets.cpp
        ${_alive_dir}/tests/test_connection_pill.cpp
        ${_alive_dir}/tests/test_freshness.cpp
        ${_alive_dir}/tests/test_load_log.cpp
        ${_alive_dir}/tests/test_reason_line.cpp
        ${_alive_dir}/tests/test_tab_activity.cpp
        ${_alive_dir}/tests/test_view_freshness.cpp
        ${CMAKE_SOURCE_DIR}/src/runtime/blueprint_runtime/tests/test_view_header_format.cpp
        ${CMAKE_SOURCE_DIR}/src/runtime/ui/tests/test_run_heartbeat.cpp
        ${CMAKE_SOURCE_DIR}/tests/support/alive/evaluation_packet.cpp
        ${CMAKE_SOURCE_DIR}/tests/support/alive/host_frame.cpp
        ${CMAKE_SOURCE_DIR}/tests/support/alive/log_files.cpp)
    target_include_directories(caliper_alive_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
    if(UNIX)
        target_sources(caliper_alive_tests PRIVATE ${_alive_dir}/tests/platform/test_python_launch_posix.cpp)
    endif()
    target_link_libraries(caliper_alive_tests PRIVATE caliper_alive caliper_builder_test_main caliper_test_support)
    target_compile_definitions(caliper_alive_tests PRIVATE
        CALIPER_ALIVE_TEST_PYTHON="${_alive_python}"
        CALIPER_ALIVE_PYTHONPATH="${CMAKE_SOURCE_DIR}/sdk/python"
        CALIPER_ALIVE_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/alive-test-tmp")
    set_target_properties(caliper_alive_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    set(_alive_test_args)
    if(APPLE OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET caliper_vulkan_backend))
        target_sources(caliper_alive_tests PRIVATE
            ${CMAKE_SOURCE_DIR}/tests/interface/test_live_net.cpp
            ${CMAKE_SOURCE_DIR}/src/runtime/loading/workspace_loading.cpp)
        target_compile_definitions(caliper_alive_tests PRIVATE CALIPER_TEST_ALIVE_NETWORK=1)
        target_link_libraries(caliper_alive_tests PRIVATE libcaliper caliper_net)
        # Keep the normal Alive suite headless without a renderer requirement.
        set(_alive_test_args "--test-case-exclude=live/net:*")
        set(_alive_hub_restart_case "live/net: an orderly hub restart waits for a new producer")
        set(_alive_run_step_case "live/net: the run bar and the status bar show the newest step of the run")
        foreach(_name hub_restart run_step)
            add_test(NAME caliper_alive_${_name} COMMAND caliper_alive_tests "--test-case=${_alive_${_name}_case}")
            set_tests_properties(caliper_alive_${_name} PROPERTIES LABELS "builder;live_session"
                TIMEOUT 0 RESOURCE_LOCK gpu SKIP_RETURN_CODE 77
                ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_alive_${_name}")
        endforeach()
    endif()
    add_test(NAME caliper_alive COMMAND caliper_alive_tests ${_alive_test_args})
    set_tests_properties(caliper_alive PROPERTIES LABELS "builder" TIMEOUT 0
        ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1;CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_alive")
    caliper_headless_test(caliper_alive_tests KEEP_PROGRAM TESTS caliper_alive)
    if(TARGET caliper-alive-shot)
        add_test(NAME caliper_alive_shot COMMAND caliper-alive-shot --scenario overview
            --out ${CMAKE_CURRENT_BINARY_DIR}/alive-overview-shot.png)
        set_tests_properties(caliper_alive_shot PROPERTIES LABELS "builder" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "${CALIPER_ENV_AGENT_OFFLINE}=1" SKIP_REGULAR_EXPRESSION "caliper_alive_shot skipped")
    endif()
    if(_alive_python AND EXISTS "${_alive_python}")
        add_test(NAME caliper_launch_stages_py
            COMMAND "${_alive_python}" -m pytest "${CMAKE_SOURCE_DIR}/sdk/python/tests/test_load_stages.py" -q
                -o "cache_dir=${CMAKE_CURRENT_BINARY_DIR}/pytest-cache-launch-stages")
        # The conftest.py of these tests asks Torch for Metal, which opens the device.
        set_tests_properties(caliper_launch_stages_py PROPERTIES LABELS "builder" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/sdk/python;${CALIPER_ENV_AGENT_OFFLINE}=1")
    endif()
endif()

if(TARGET caliper)
    target_link_libraries(caliper PRIVATE caliper_alive)
endif()
if(TARGET caliper_builder_pane_tests)
    target_link_libraries(caliper_builder_pane_tests PRIVATE caliper_alive)
endif()
