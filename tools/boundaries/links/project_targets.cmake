# BUILDSYSTEM_TARGETS includes interfaces without sources and excludes imports.
# The graph alone gives both kinds of interface the same shape.
function(caliper_link_targets dir)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    file(RELATIVE_PATH folder "${CMAKE_SOURCE_DIR}" "${dir}")
    foreach(name IN LISTS targets)
        get_property(kind TARGET "${name}" PROPERTY TYPE)
        if(NOT kind STREQUAL "UTILITY")
            file(APPEND "${CMAKE_BINARY_DIR}/project-targets.tsv" "${name}\t${folder}\n")
        endif()
    endforeach()
    get_property(children DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        caliper_link_targets("${child}")
    endforeach()
endfunction()

# Queue the inventory after the deferred test declarations in the root directory.
file(WRITE "${CMAKE_BINARY_DIR}/project-targets.tsv" "")
cmake_language(DEFER CALL cmake_language DEFER CALL caliper_link_targets "${CMAKE_SOURCE_DIR}")
