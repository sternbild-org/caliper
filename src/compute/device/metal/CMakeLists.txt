# Only native Apple targets have Metal and the Objective-C runtime.
if(APPLE AND NOT EMSCRIPTEN)
    caliper_register_adapter(metal.mm)
    # Buffer deallocators capture the mapping until the last GPU use.
    set_source_files_properties(metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(${device_target} PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(${device_target} PRIVATE "-framework Metal" "-framework Foundation")
endif()
