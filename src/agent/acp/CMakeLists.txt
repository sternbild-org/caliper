# The acp module: an Agent Client Protocol client that runs the user's own
# agent as a child process (design/acp-integration.md).
#   caliper_builder_acp   the subprocess helper, the JSON-RPC peer and AcpClient
#   caliper-acp-harness   runs one session headless and prints its transcript
#   caliper_acp_stub_agent, caliper_acp_test_child   test programs
find_package(Threads REQUIRED)

if(WIN32)
    set(_channel win)
else()
    set(_channel posix)
endif()

add_library(caliper_builder_acp STATIC
    platform/channel_${_channel}.cpp
    jsonrpc.cpp
    acp_client.cpp
    agents.cpp)
target_include_directories(caliper_builder_acp
    PUBLIC "${CALIPER_BUILDER_INCLUDE_ROOT}"
    PRIVATE "${_caliper_repo_root}/src")
target_link_libraries(caliper_builder_acp PUBLIC nlohmann_json::nlohmann_json Threads::Threads caliper_subprocess PRIVATE caliper_system)
target_compile_features(caliper_builder_acp PUBLIC cxx_std_17)
# The layers above include only these headers (tools/boundaries/includes/deps.py).
set_target_properties(caliper_builder_acp PROPERTIES PUBLIC_HEADER "acp_client.h;agents.h")

include(../../core/platform/signal_handler.cmake)
add_executable(caliper-acp-harness harness_main.cpp)
target_link_libraries(caliper-acp-harness PRIVATE caliper_builder_acp caliper_signal_handler)

if(BUILD_TESTS)
    add_executable(caliper_acp_stub_agent tests/stub_agent.cpp tests/platform/stop_${_channel}.cpp)
    target_link_libraries(caliper_acp_stub_agent PRIVATE nlohmann_json::nlohmann_json Threads::Threads)

    set(_acp_test_sources tests/test_agents.cpp)
    if(WIN32)
        # Windows returns process.unsupported for both channels.
        list(APPEND _acp_test_sources tests/platform/test_spawn_win.cpp)
    else()
        list(APPEND _acp_test_sources tests/platform/test_jsonrpc_posix.cpp tests/test_acp_client.cpp)
    endif()
    caliper_builder_add_tests(acp KEEP_MAC SOURCES ${_acp_test_sources} LIBS caliper_builder_acp)
    target_include_directories(caliper_builder_acp_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests/support")
    add_dependencies(caliper_builder_acp_tests caliper_acp_stub_agent caliper_acp_test_child)
    target_compile_definitions(caliper_builder_acp_tests PRIVATE
        CALIPER_ACP_STUB_AGENT="$<TARGET_FILE:caliper_acp_stub_agent>"
        CALIPER_ACP_TEST_CHILD="$<TARGET_FILE:caliper_acp_test_child>")

    if(NOT WIN32)
        # The harness end to end against the stub, as its own ctest.
        caliper_builder_add_tests(acp_harness SOURCES tests/test_harness.cpp LIBS caliper_builder_acp)
        add_dependencies(caliper_builder_acp_harness_tests caliper-acp-harness caliper_acp_stub_agent)
        target_compile_definitions(caliper_builder_acp_harness_tests PRIVATE
            CALIPER_ACP_HARNESS="$<TARGET_FILE:caliper-acp-harness>"
            CALIPER_ACP_STUB_AGENT="$<TARGET_FILE:caliper_acp_stub_agent>")
    endif()
endif()
