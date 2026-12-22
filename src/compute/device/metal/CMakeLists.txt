# Only native Apple targets have Metal and the Objective-C runtime.
if(APPLE AND NOT EMSCRIPTEN)
    caliper_register_adapter(metal.mm)
    # The parent target compiles this source. ARC keeps each mapping alive
    # through its buffer deallocator and balances the retained device handles.
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/metal.mm"
        TARGET_DIRECTORY ${device_target} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(${device_target} PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(${device_target} PRIVATE "-framework Metal" "-framework Foundation")
endif()
