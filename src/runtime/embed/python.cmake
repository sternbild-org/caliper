# The window and embed binding needs a host. The sender, live client
# and producer can also ship in a process without a renderer.
if(APPLE)
    nanobind_add_module(_native NB_STATIC sdk/python/src/_native.mm)

    target_include_directories(_native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/sdk/python/src)
    # Publish the view API with the full host. Header-only embedders can
    # disable it when they supply no implementation of the view functions.
    option(CALIPER_PY_VIEWS "Bind the embed v1.2 view API when embed.h declares it" ON)
    if(NOT CALIPER_PY_VIEWS)
        target_compile_definitions(_native PRIVATE CALIPER_PY_DISABLE_VIEWS=1)
    endif()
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
