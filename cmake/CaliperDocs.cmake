# Caliper MCP and the Mac bundle share one tree, also in builds without the builder.
set(_mcp_docs "${CMAKE_BINARY_DIR}/generated/docs")

# The documentation environment is independent of the Python that builds the app.
get_filename_component(_docs_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_program(_docs_python NAMES python3 python
    PATHS "${_docs_root}/.docs-venv/bin" "${_docs_root}/.docs-venv/Scripts"
    NO_DEFAULT_PATH)
if(NOT _docs_python)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    set(_docs_python "${Python3_EXECUTABLE}")
endif()

# Both CMake scopes need the interpreter and output path. Define the target once.
include_guard(GLOBAL)
if(_docs_python)
    execute_process(COMMAND "${_docs_python}" -c
        "from tools.docs.served_pages import SnippetPreprocessor; SnippetPreprocessor.get_syntax_mask"
        WORKING_DIRECTORY "${_docs_root}"
        RESULT_VARIABLE _docs_imports ERROR_VARIABLE _docs_error)
endif()

if(NOT _docs_imports STREQUAL "0")
    if(APPLE)
        # The default Mac build includes the bundle. Keep its dependencies and
        # test visible even when the documentation tools are missing.
        string(CONCAT _docs_required
            "caliper-bundle requires Python with MkDocs and pymdown-extensions (Snippets). "
            "Install the docs extra and configure again.")
        if(CALIPER_PACKAGE_BUILD)
            message(FATAL_ERROR "${_docs_required}\n${_docs_error}")
        endif()
        add_custom_target(caliper-mcp-docs
            COMMAND "${CMAKE_COMMAND}" -E echo "${_docs_required}"
            COMMAND "${CMAKE_COMMAND}" -E false
            BYPRODUCTS "${_mcp_docs}.stamp"
            VERBATIM)
    else()
        # Other platforms package no pages. The server can read a caller's folder.
        message(STATUS "Caliper MCP pages omitted. Install the docs extra and configure again to expand them.")
    endif()
    return()
endif()

# Includes can name files anywhere in the repository. Refresh the tree on each
# build and update the stamp before the bundle copies and signs the pages.
add_custom_target(caliper-mcp-docs
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_mcp_docs}"
    COMMAND "${_docs_python}" -m tools.docs.served_pages "${_mcp_docs}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${_mcp_docs}.stamp"
    BYPRODUCTS "${_mcp_docs}.stamp"
    WORKING_DIRECTORY "${_docs_root}"
    COMMENT "Expand examples in Caliper MCP documentation"
    VERBATIM)
