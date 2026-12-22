# The library manifests pass through both the blueprint parser and the
# program compiler. Neither module owns this integration test.
caliper_builder_add_tests(piece_layouts SOURCES test_piece_layouts.cpp
    LIBS caliper_builder_blueprint caliper_programs)

# The server fixture acts as an MCP client. An isolated core build has
# no MCP client and a standalone build without a store has no server.
if(UNIX AND TARGET caliper_builder_session_host AND TARGET caliper_builder_mcp)
    caliper_builder_add_tests(command_server SOURCES platform/test_command_server_posix.cpp
        LIBS caliper_builder_session_host caliper_builder_mcp caliper_ui_vm)
endif()
