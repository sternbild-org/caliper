# Instrument ABI fixes the UI sources at the submodule revisions. Consumers
# select their own backend, so a headless test needs no window system.
foreach(plot imgui implot implot3d)
    string(TOUPPER "${plot}" name)
    set(${name}_SRC_DIR "${THIRD_PARTY_DIR}/${plot}")
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/wrappers/${plot}" EXCLUDE_FROM_ALL)
endforeach()
