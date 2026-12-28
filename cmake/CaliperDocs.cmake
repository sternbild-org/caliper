# The source build of the WGSL library already selects Python3. A standalone
# builder or a build with a prebuilt library can reach this point without it.
if(NOT Python3_Interpreter_FOUND)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
endif()

get_filename_component(_docs_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_mcp_docs "${CMAKE_BINARY_DIR}/generated/docs")
# Examples can come from any source folder. Refresh the tree on each build
# and update the stamp before the bundle copies and signs the pages.
add_custom_target(caliper-mcp-docs ALL
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${_mcp_docs}"
    COMMAND "${Python3_EXECUTABLE}" -I -S "${_docs_root}/tools/docs/served_pages.py" "${_mcp_docs}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${_mcp_docs}.stamp"
    BYPRODUCTS "${_mcp_docs}.stamp"
    COMMENT "Expand examples in Caliper MCP documentation"
    VERBATIM)
