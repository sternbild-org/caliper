caliper_register_adapter(host.cpp)
# Browser views receive bytes over the wire. Only native processes share a name.
if(EMSCRIPTEN)
    target_sources(${device_target} PRIVATE platform/segment_web.cpp)
elseif(WIN32)
    target_sources(${device_target} PRIVATE platform/segment_win.cpp)
else()
    # The Mac sender needs shared files without the device frameworks.
    # The conformance fixture builds a separate registry in the same project.
    add_library(${device_target}_segments STATIC platform/segment_posix.cpp)
    target_include_directories(${device_target}_segments PRIVATE
        "${device_root}/src" "${device_root}/sdk/instrument/include")
    set_target_properties(${device_target}_segments PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(APPLE)
        target_sources(${device_target}_segments PRIVATE platform/backing_mac.cpp)
    else()
        target_sources(${device_target}_segments PRIVATE platform/backing_linux.cpp)
    endif()
    target_link_libraries(${device_target} PRIVATE ${device_target}_segments)
endif()
