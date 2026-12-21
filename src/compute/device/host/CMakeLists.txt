caliper_register_adapter(host.cpp)
# Browser views receive bytes over the wire. Only native processes share a name.
if(EMSCRIPTEN)
    target_sources(${device_target} PRIVATE segment_web.cpp)
elseif(WIN32)
    target_sources(${device_target} PRIVATE segment_win.cpp)
else()
    target_sources(${device_target} PRIVATE segment_posix.cpp)
    # The standalone sender needs only the mapper, without any GPU framework.
    set_property(TARGET ${device_target} PROPERTY segment_mapper "${CMAKE_CURRENT_SOURCE_DIR}/segment_posix.cpp")
endif()
