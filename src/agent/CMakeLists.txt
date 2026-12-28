# The command clients and the sidecar share the builder test helpers.
foreach(module acp mcp sidecar)
    add_subdirectory(${module})
endforeach()
