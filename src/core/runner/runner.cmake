# The model runner of Hosted Runs (src/core/runner/model_runner.h,
# design/hosted-runs.md), included from the top-level CMakeLists.txt with the
# builder session. The caliper executable links it; its tests start real child
# processes and, with a Python that imports Caliper Py, the stand-in run
# src/core/runner/tests/stand_in_run.py.
#
#   caliper_runner         the child processes, the runner's connection and
#                          the model runner
#   caliper_runner_tests   ctest caliper_runner (POSIX only: the Windows
#                          process code compiles and is not tested)
set(_runner_dir ${CMAKE_SOURCE_DIR}/src/core/runner)
add_library(caliper_runner STATIC ${_runner_dir}/model_runner.cpp ${_runner_dir}/run_connection.cpp)
if(WIN32)
    target_sources(caliper_runner PRIVATE ${_runner_dir}/../platform/child_process_win.cpp)
else()
    target_sources(caliper_runner PRIVATE ${_runner_dir}/../platform/child_process_posix.cpp)
endif()
target_link_libraries(caliper_runner PUBLIC caliper_builder_session caliper_net caliper_app_paths)
target_link_libraries(caliper_runner PRIVATE caliper_workspace_files)
target_include_directories(caliper_runner PUBLIC ${CMAKE_SOURCE_DIR}/src)
set_target_properties(caliper_runner PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    target_compile_options(caliper_runner PRIVATE -Wall -Wextra)
endif()
target_link_libraries(caliper PRIVATE caliper_runner)

if(BUILD_TESTS AND TARGET doctest::doctest AND NOT WIN32)
    # A Python that imports Caliper Py from this checkout: the acceptance Python, else
    # the builder's test Python; without one the runs of the stand-in skip.
    set(_runner_python "${CALIPER_ACCEPTANCE_PYTHON}")
    if(NOT _runner_python)
        set(_runner_python "${CALIPER_BUILDER_TEST_PYTHON}")
    endif()
    add_executable(caliper_runner_tests ${_runner_dir}/tests/test_model_runner.cpp)
    target_include_directories(caliper_runner_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests)
    target_link_libraries(caliper_runner_tests PRIVATE caliper_runner caliper_builder_test_main doctest::doctest)
    target_compile_definitions(caliper_runner_tests PRIVATE
        CALIPER_RUNNER_TEST_PYTHON="${_runner_python}"
        CALIPER_RUNNER_PYTHONPATH="${CMAKE_SOURCE_DIR}/sdk/python"
        CALIPER_RUNNER_STAND_IN="${_runner_dir}/tests/stand_in_run.py"
        CALIPER_RUNNER_TEST_TMP="${CMAKE_CURRENT_BINARY_DIR}/runner-test-tmp")
    set_target_properties(caliper_runner_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_runner COMMAND caliper_runner_tests)
    # The runs with Torch ask it for its accelerator, which opens the device.
    set_tests_properties(caliper_runner PROPERTIES LABELS "builder" TIMEOUT 0 COST 42 RESOURCE_LOCK gpu
        ENVIRONMENT "CALIPER_AGENT_OFFLINE=1;CALIPER_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}/app-data/caliper_runner")
    caliper_headless_test(caliper_runner_tests TESTS caliper_runner)

    # Two hidden apps, each with a managed run of the stand-in (tests/interface/test_app_route.cpp).
    if(TARGET caliper_app_route_tests AND _runner_python)
        target_compile_definitions(caliper_app_route_tests PRIVATE
            CALIPER_RUNNER_TEST_PYTHON="${_runner_python}"
            CALIPER_RUNNER_PYTHONPATH="${CMAKE_SOURCE_DIR}/sdk/python"
            CALIPER_RUNNER_STAND_IN="${_runner_dir}/tests/stand_in_run.py")
        add_test(NAME caliper_side_by_side_runs COMMAND caliper_app_route_tests "--test-case=side by side*")
        set_tests_properties(caliper_side_by_side_runs PROPERTIES LABELS "cli;builder" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "CALIPER_TEST_CALIPER_EXE=$<TARGET_FILE:caliper>;CALIPER_AGENT_OFFLINE=1")
    endif()
endif()

if(BUILD_TESTS AND NOT WIN32)
    add_executable(caliper-interpret-command-host ${CMAKE_SOURCE_DIR}/tests/commands/interp/command_host.cpp)
    target_link_libraries(caliper-interpret-command-host PRIVATE caliper_runner caliper_builder_session_host)
    target_compile_features(caliper-interpret-command-host PRIVATE cxx_std_17)
endif()
