# The standalone sender, native hosts and browser all use protocol services.
# Select one implementation of each service before any consumer compiles.
include_guard(GLOBAL)
if(EMSCRIPTEN)
    set(CALIPER_OS web)
elseif(APPLE)
    set(CALIPER_OS mac)
elseif(WIN32)
    set(CALIPER_OS win)
else()
    # Linux hosts use procfs and cgroup v2 for capacity and pressure.
    set(CALIPER_OS linux)
endif()

set(_platform "${CMAKE_CURRENT_LIST_DIR}")
add_library(caliper_system STATIC
    ${_platform}/memory_${CALIPER_OS}.cpp
    ${_platform}/pressure_${CALIPER_OS}.cpp)
target_include_directories(caliper_system PUBLIC ${_platform}/../..)
target_compile_features(caliper_system PUBLIC cxx_std_17)
# The embed library and Python extensions both include this archive.
set_target_properties(caliper_system PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(APPLE)
    # Python and the sender share the Mac uptime clock for stage timestamps.
    target_sources(caliper_system PRIVATE ${_platform}/clock_mac.cpp)
else()
    target_sources(caliper_system PRIVATE ${_platform}/clock_standard.cpp)
endif()
if(EMSCRIPTEN)
    target_sources(caliper_system PRIVATE ${_platform}/process_web.cpp)
else()
    # Native processes can open a host log, even without a graphics device.
    target_sources(caliper_system PRIVATE ${_platform}/load_log_native.cpp)
    # Both the hub and the command server publish a local discovery token.
    target_sources(caliper_system PRIVATE ${_platform}/random_${CALIPER_OS}.cpp)
    if(WIN32)
        target_sources(caliper_system PRIVATE ${_platform}/process_win.cpp)
    else()
        target_sources(caliper_system PRIVATE ${_platform}/process_posix.cpp)
        # Both child launchers need a copy of the native environment.
        target_sources(caliper_system PRIVATE ${_platform}/environment_${CALIPER_OS}.cpp)
    endif()
    if(NOT APPLE)
        # Device queries also serve the standalone sender without the renderer.
        target_sources(caliper_system PRIVATE ${_platform}/driver_${CALIPER_OS}.cpp)
        target_link_libraries(caliper_system PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()
