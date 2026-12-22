# Only native Apple targets have Metal and the Objective-C runtime.
if(APPLE AND NOT EMSCRIPTEN)
    caliper_register_adapter(metal.mm torch_submit.hpp)
    # Only the LibTorch consumer links framework symbols. Supply its queue
    # hook as an installed header and keep the sender independent of LibTorch.
    set(submit_header "${CMAKE_CURRENT_BINARY_DIR}/include/caliper/detail/torch_submit.hpp")
    configure_file(torch_submit.hpp "${submit_header}" COPYONLY)
    set_property(TARGET ${device_target} PROPERTY torch_headers "${CMAKE_CURRENT_BINARY_DIR}/include")
    install(FILES "${submit_header}" DESTINATION include/caliper-cpp/caliper/detail COMPONENT cpp)
    # The parent target compiles this source. ARC keeps each mapping alive
    # through its buffer deallocator and balances the retained device handles.
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/metal.mm"
        TARGET_DIRECTORY ${device_target} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(${device_target} PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(${device_target} PRIVATE "-framework Metal" "-framework Foundation")
endif()
