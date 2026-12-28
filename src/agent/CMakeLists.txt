# The command clients and the sidecar share the builder test helpers.
foreach(module acp mcp sidecar)
    add_subdirectory(${module})
endforeach()

include("${_caliper_repo_root}/cmake/CaliperDocs.cmake")
if(TARGET caliper-mcp-docs)
    add_dependencies(caliper-mcp caliper-mcp-docs)
    if(TARGET caliper_builder_mcp_tests AND NOT WIN32)
        # The process fixture uses POSIX pipes.
        target_sources(caliper_builder_mcp_tests PRIVATE mcp/tests/test_served_pages.cpp)
    endif()
else()
    # The existing resource tests also run in a checkout without the docs tools.
    set(_mcp_docs "${_caliper_repo_root}/docs")
endif()

foreach(suite caliper_builder_mcp_tests caliper_builder_mcp_acceptance_tests caliper_builder_mcp_app_tests)
    if(TARGET ${suite})
        target_compile_definitions(${suite} PRIVATE CALIPER_MCP_DOCS_DIR="${_mcp_docs}")
    endif()
endforeach()
