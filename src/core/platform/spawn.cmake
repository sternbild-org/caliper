# The runner and the builder both set the working folder during posix_spawn.
# The standalone builder also enters here without the runner.
include_guard(GLOBAL)
if(UNIX)
    if(APPLE)
        set(_spawn_os mac)
    else()
        set(_spawn_os linux)
    endif()
    add_library(caliper_spawn STATIC "${CMAKE_CURRENT_LIST_DIR}/spawn_${_spawn_os}.cpp")
    target_include_directories(caliper_spawn PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../..")
    target_link_libraries(caliper_spawn PUBLIC caliper_system)
    set_target_properties(caliper_spawn PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
