# The source build of the WGSL library already selects Python3. A standalone
# builder or a build with a prebuilt library can reach this point without it.
if(NOT Python3_Interpreter_FOUND)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
endif()

get_filename_component(_docs_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_mcp_docs "${CMAKE_BINARY_DIR}/generated/docs")
# Check the pages on each build because examples can come from any source
# folder. Only a change to the served files requires a new bundle signature.
add_custom_target(caliper-mcp-docs ALL
    COMMAND "${Python3_EXECUTABLE}" -I -S "${_docs_root}/tools/docs/served_pages.py" "${_mcp_docs}"
    BYPRODUCTS "${_mcp_docs}.stamp"
    COMMENT "Expand examples in Caliper MCP documentation"
    VERBATIM)
