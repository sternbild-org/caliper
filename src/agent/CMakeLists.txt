# The command clients and the sidecar share the builder test helpers.
foreach(module acp mcp sidecar)
    add_subdirectory(${module})
endforeach()

# The documentation environment is separate from the Python that builds the app.
find_program(_docs_python NAMES python3 python
    PATHS "${_caliper_repo_root}/.docs-venv/bin" "${_caliper_repo_root}/.docs-venv/Scripts"
    NO_DEFAULT_PATH)
if(NOT _docs_python)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    set(_docs_python "${Python3_EXECUTABLE}")
endif()
if(_docs_python)
    execute_process(COMMAND "${_docs_python}" -c
        "from tools.docs.served_pages import SnippetPreprocessor; SnippetPreprocessor.get_syntax_mask"
        WORKING_DIRECTORY "${_caliper_repo_root}"
        RESULT_VARIABLE _docs_imports ERROR_QUIET)
endif()

if(_docs_imports STREQUAL "0")
    set(_mcp_docs "${CMAKE_BINARY_DIR}/generated/docs")
    # Includes can name files anywhere in the repository. Refresh the tree on
    # each server build to pick up changed examples and remove retired pages.
    add_custom_target(caliper-mcp-docs
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_mcp_docs}"
        COMMAND "${_docs_python}" -m tools.docs.served_pages "${_mcp_docs}"
        WORKING_DIRECTORY "${_caliper_repo_root}"
        COMMENT "Expand examples in Caliper MCP documentation"
        VERBATIM)
    add_dependencies(caliper-mcp caliper-mcp-docs)
    if(TARGET caliper_builder_mcp_tests AND NOT WIN32)
        # The process fixture uses POSIX pipes.
        target_sources(caliper_builder_mcp_tests PRIVATE mcp/tests/test_served_pages.cpp)
    endif()
else()
    message(STATUS "Caliper MCP pages omitted. Install the docs extra and configure again to build them.")
    # The existing resource tests also run in a checkout without the docs tools.
    set(_mcp_docs "${_caliper_repo_root}/docs")
endif()

foreach(suite caliper_builder_mcp_tests caliper_builder_mcp_acceptance_tests caliper_builder_mcp_app_tests)
    if(TARGET ${suite})
        target_compile_definitions(${suite} PRIVATE CALIPER_MCP_DOCS_DIR="${_mcp_docs}")
    endif()
endforeach()
