# The command server fixture acts as an MCP client. It needs both the
# server and the client, and the standalone Windows build lacks a server.
foreach(module acp mcp sidecar)
    add_subdirectory(${module})
endforeach()
if(BUILD_TESTS AND TARGET caliper_builder_session_host)
    caliper_builder_add_tests(command_server SOURCES ../../tests/commands/test_command_server.cpp
        LIBS caliper_builder_session_host caliper_builder_mcp ${CALIPER_SESSION_LIBS})
endif()
