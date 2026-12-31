# The command clients and the sidecar share the builder test helpers.
foreach(module acp mcp sidecar)
    add_subdirectory(${module})
endforeach()

if(CALIPER_BUILDER_STANDALONE)
    include("${_caliper_repo_root}/cmake/CaliperDocs.cmake")
endif()
add_dependencies(caliper-mcp caliper-mcp-docs)

if(TARGET caliper_builder_mcp_tests AND NOT WIN32)
    # The process fixture uses POSIX pipes.
    target_sources(caliper_builder_mcp_tests PRIVATE mcp/tests/test_served_pages.cpp)
    foreach(suite caliper_builder_mcp_tests caliper_builder_mcp_acceptance_tests caliper_builder_mcp_app_tests)
        if(TARGET ${suite})
            target_compile_definitions(${suite} PRIVATE CALIPER_MCP_DOCS_DIR="${_mcp_docs}")
        endif()
    endforeach()
endif()
