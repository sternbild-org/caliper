# The window and embed binding needs a host. The sender, live client
# and producer can also ship in a process without a renderer.
if(APPLE)
    nanobind_add_module(_native NB_STATIC
        sdk/python/src/_native.mm
        sdk/python/src/dlpack_import.cpp
        sdk/python/src/shared_buffer.cpp
        sdk/python/src/log_ring.cpp
        sdk/python/src/glfw_input.cpp
        sdk/python/src/heartbeat_panel.cpp
        sdk/python/src/window_probes_mac.mm
        sdk/python/src/snapshot_slots.cpp
        sdk/python/src/snapshot_apply.cpp
        sdk/python/src/render_owner_mac.mm
        sdk/python/src/embedded_window_mac.mm)

    target_include_directories(_native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/sdk/python/src)
    target_compile_options(_native PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    # CI and the wheel collect all extension modules from one directory.
    set_target_properties(_native PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/sdk/python")

    target_link_libraries(_native PRIVATE
        libcaliper
        caliper_device
        caliper::sdk
        glfw
        "-framework Cocoa"
        "-framework QuartzCore"
        "-framework Metal"
        "-framework IOKit")

    # Export ONLY the module init. libcaliper's static deps (DuckDB, ImGui, GLFW, ...)
    # are built with default visibility; left exported, dyld would coalesce their
    # weak C++ symbols with another extension's copy (e.g. the duckdb wheel) in the
    # same process.
    target_link_options(_native PRIVATE "LINKER:-exported_symbol,_PyInit__native")

    install(TARGETS _native LIBRARY DESTINATION caliper COMPONENT python)
endif()

# The viewer process ships inside the wheel as caliper/bin/caliper-viewer.
if(TARGET caliper-viewer)
    install(TARGETS caliper-viewer RUNTIME DESTINATION caliper/bin COMPONENT python)
endif()
