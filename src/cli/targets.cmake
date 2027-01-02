# Setup can run without a checkout. Keep the wheel manifest and download helper in both executables.
set(_setup_manifest "${CMAKE_SOURCE_DIR}/pyproject.toml")
set(_download_script "${CMAKE_SOURCE_DIR}/src/cli/demo_download.py")
set(_setup_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/setup_inputs.cpp")
add_custom_command(OUTPUT "${_setup_cpp}"
    COMMAND ${CMAKE_COMMAND} "-DOUT=${_setup_cpp}" "-DHEADERS=cli/demo_downloads.h;cli/cli_setup.h" -DNAMESPACE=caliper_host
            "-DTEXTS=kDemoDownloadCode=${_download_script};kSetupManifest=${_setup_manifest}" -P "${CMAKE_SOURCE_DIR}/cmake/embed_text.cmake"
    DEPENDS "${CMAKE_SOURCE_DIR}/cmake/embed_text.cmake" "${_download_script}" "${_setup_manifest}"
    VERBATIM)

# Managed Python runtime discovery, optional feature catalog, and Demo Manager
# (src/cli/cli_setup.h, src/cli/cli_demo.h), shared by `caliper setup`,
# `caliper demo`, the unit tests, and the app settings surface.
add_library(caliper_cli_setup STATIC
    src/cli/demo_catalog.cpp
    src/cli/demo_requirements.cpp
    src/cli/demo_folder.cpp
    src/cli/demo_receipt.cpp
    src/cli/demo_checkout.cpp
    src/cli/demo_environment.cpp
    src/cli/demo_downloads.cpp
    "${_setup_cpp}"
    src/cli/demo_status.cpp
    src/cli/demo_report.cpp
    src/cli/demo_install.cpp
    src/cli/platform/tools.cpp
    src/cli/cli_setup.cpp
    src/cli/cli_demo.cpp)
target_include_directories(caliper_cli_setup PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_cli_setup PUBLIC caliper_host_lib caliper_app_paths caliper_net
    PRIVATE caliper_workspace_files tomlplusplus::tomlplusplus)
target_compile_definitions(caliper_cli_setup PRIVATE CALIPER_EXECUTABLE_SUFFIX="${CMAKE_EXECUTABLE_SUFFIX}")
if(WIN32)
    target_sources(caliper_cli_setup PRIVATE src/cli/platform/tools_win.cpp)
else()
    if(APPLE)
        set(_cli_os mac)
    else()
        set(_cli_os linux)
    endif()
    target_sources(caliper_cli_setup PRIVATE src/cli/platform/tools_posix.cpp
        src/cli/platform/package_${_cli_os}.cpp)
    target_link_libraries(caliper_cli_setup PRIVATE caliper_spawn)
endif()
set_target_properties(caliper_cli_setup PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)

# The template files that `caliper new` writes (src/cli/new_template.h): embedded
# at build time from examples/hello_world/ so the template and the worked example
# stay identical.
set(_new_template_dir "${CMAKE_SOURCE_DIR}/examples/hello_world")
set(_new_template_cpp "${CMAKE_BINARY_DIR}/generated/caliper_new_template.cpp")
add_custom_command(OUTPUT "${_new_template_cpp}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND} "-DSRC_DIR=${_new_template_dir}" "-DOUT=${_new_template_cpp}"
            -P "${CMAKE_SOURCE_DIR}/cmake/embed_new_template.cmake"
    DEPENDS "${CMAKE_SOURCE_DIR}/cmake/embed_new_template.cmake"
            "${_new_template_dir}/CMakeLists.txt"
            "${_new_template_dir}/hello_world.caliper.toml"
            "${_new_template_dir}/hello_world.cpp"
            "${_new_template_dir}/tests/test_hello_world.cpp"
    COMMENT "Embedding the caliper new template"
    VERBATIM)
add_library(caliper_new_template STATIC "${_new_template_cpp}")
target_include_directories(caliper_new_template PRIVATE "${CMAKE_SOURCE_DIR}/src")
set_target_properties(caliper_new_template PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)

# The executable and its command tests use the same signal handler,
# build command, setup routines and embedded template.
add_library(caliper_cli STATIC src/cli/cli_build.cpp src/cli/cli.cpp)
target_link_libraries(caliper_cli PUBLIC caliper_cli_setup PRIVATE caliper_new_template caliper_signal_handler)
if(TARGET caliper_builder_mcp)
    target_sources(caliper_cli PRIVATE src/cli/cli_commands.cpp)
    # The inline parser in cli.h and the dispatcher must see the same commands.
    target_compile_definitions(caliper_cli PUBLIC CALIPER_WITH_BUILDER=1)
    target_link_libraries(caliper_cli PRIVATE caliper_builder_mcp)
endif()
if(BUILD_TESTS)
    caliper_module_tests(cli KEEP_MAC SOURCES
        tests/commands/test_cli.cpp tests/commands/test_instrument_search.cpp
        src/cli/tests/test_cli_setup.cpp src/cli/tests/test_demo_catalog.cpp
        src/cli/tests/test_demo_requirements.cpp
        src/cli/tests/test_demo_folder.cpp
        src/cli/tests/test_demo_receipt.cpp
        src/cli/tests/test_demo_checkout.cpp
        src/cli/tests/test_demo_environment.cpp
        src/cli/tests/test_demo_downloads.cpp
        src/cli/tests/test_demo_status.cpp
        src/cli/tests/test_demo_report.cpp
        LIBS caliper_cli caliper::sdk_testing caliper_test_run_marker tomlplusplus::tomlplusplus)
    target_include_directories(caliper_cli_tests PRIVATE tests)
    if(TARGET caliper_builder_mcp)
        target_link_libraries(caliper_cli_tests PRIVATE caliper_builder_commands)
        if(UNIX)
            target_sources(caliper_cli_tests PRIVATE
                tests/commands/platform/test_cli_session_posix.cpp
                src/agent/mcp/tests/fake_http.cpp)
            target_link_libraries(caliper_cli_tests PRIVATE caliper_builder_session_host)
        endif()
    endif()
    if(UNIX)
        target_sources(caliper_cli_tests PRIVATE
            # Demo operations require the POSIX tool runner.
            tests/commands/test_demo_removal.cpp
            src/cli/tests/test_demo_install.cpp
            src/cli/tests/test_cli_demo.cpp
            src/cli/tests/platform/test_cli_posix.cpp
            src/cli/tests/platform/test_demo_posix.cpp
            src/cli/tests/platform/test_demo_receipt_posix.cpp
            src/cli/tests/platform/test_setup_posix.cpp
            src/cli/tests/platform/test_url_posix.cpp)
        target_link_libraries(caliper_cli_tests PRIVATE caliper_workspace_files)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            target_sources(caliper_cli_tests PRIVATE src/cli/tests/platform/test_setup_linux.cpp)
        endif()
    endif()
    caliper_instrument_fixture(caliper_cli_tests hello_world)
    # The server fixtures use process signals and local sockets.
    set_tests_properties(caliper_cli_tests PROPERTIES RUN_SERIAL TRUE)
endif()
