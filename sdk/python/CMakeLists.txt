# Sender bindings share the Python interpreter and nanobind package of the wheel.

# A wheel ships the browser's WebAssembly views only when they are in
# caliper/_web/ before it is built; this warns without them, or fails in CI.
if(SKBUILD)
    include(${CMAKE_CURRENT_SOURCE_DIR}/check_web_views.cmake)
endif()


# caliper._live — POSIX client with a Metal device bridge on macOS.
if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    nanobind_add_module(_live NB_STATIC src/_live.cpp)
    set_target_properties(_live PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(APPLE)
        target_sources(_live PRIVATE src/platform/submission_mac.cpp)
        target_link_libraries(_live PRIVATE caliper_live_posix)
        target_link_options(_live PRIVATE "LINKER:-exported_symbol,_PyInit__live")
    else()
        target_sources(_live PRIVATE src/platform/submission_linux.cpp)
        target_link_libraries(_live PRIVATE caliper_live_posix ${CMAKE_DL_LIBS})
        set(live_exports "${CMAKE_CURRENT_BINARY_DIR}/live.exports")
        file(GENERATE OUTPUT "${live_exports}" CONTENT "{ global: PyInit__live; local: *; };\n")
        target_link_options(_live PRIVATE "LINKER:--version-script=${live_exports}")
        set_property(TARGET _live APPEND PROPERTY LINK_DEPENDS "${live_exports}")
    endif()
    install(TARGETS _live LIBRARY DESTINATION caliper COMPONENT python)
endif()

# The first GPU program loads the headless producer. Both bindings use the
# same runtime, WGSL compiler and sandbox without linking libcaliper.
if(APPLE AND TARGET caliper_producer)
    if(SKBUILD AND NOT (TARGET caliper::wgsl AND TARGET caliper_programs))
        message(FATAL_ERROR "The package build of caliper._producer needs the runtime WGSL compiler "
            "(caliper::wgsl) and the sandbox (caliper_programs). pyproject.toml gives them with "
            "CALIPER_WGSL_FROM_SOURCE=ON, which needs Rust, and CALIPER_WITH_BUILDER=ON.")
    endif()
    nanobind_add_module(_producer NB_STATIC src/_producer.mm)
    target_compile_options(_producer PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    set_target_properties(_producer PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(_producer PRIVATE caliper_producer "-framework Metal" "-framework Foundation")
    target_link_options(_producer PRIVATE "LINKER:-exported_symbol,_PyInit__producer")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(CALIPER_WITH_VULKAN AND TARGET caliper::wgsl AND TARGET caliper_programs)
        nanobind_add_module(_producer NB_STATIC src/_producer.cpp)
        target_link_libraries(_producer PRIVATE caliper_producer volk::volk)
        set(producer_exports "${CMAKE_CURRENT_BINARY_DIR}/producer.exports")
        file(GENERATE OUTPUT "${producer_exports}" CONTENT "{ global: PyInit__producer; local: *; };\n")
        target_link_options(_producer PRIVATE "LINKER:--version-script=${producer_exports}")
        set_property(TARGET _producer APPEND PROPERTY LINK_DEPENDS "${producer_exports}")
    elseif(SKBUILD)
        message(FATAL_ERROR "The Linux wheel needs Vulkan, the runtime WGSL compiler and the program sandbox. "
            "Enable CALIPER_WITH_VULKAN, CALIPER_WGSL_FROM_SOURCE and CALIPER_WITH_BUILDER.")
    endif()
endif()
if(TARGET _producer)
    target_include_directories(_producer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src)
    set_target_properties(_producer PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    install(TARGETS _producer LIBRARY DESTINATION caliper COMPONENT python)
endif()

# caliper._netio — the native sender of caliper.serve() (sdk/python/src/_netio.cpp):
# sockets, the protocol's upgrade checks, encoding and sending on a thread that
# never takes the GIL. It links only caliper_net (src/protocol/net), no libcaliper;
# sdk/python/netio/CMakeLists.txt builds the same module on its own.
nanobind_add_module(_netio NB_STATIC src/_netio.cpp)
target_link_libraries(_netio PRIVATE caliper_sender)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(_netio PRIVATE src/platform/probe_linux.cpp)
    target_link_libraries(_netio PRIVATE caliper_device ${CMAKE_DL_LIBS})
else()
    target_sources(_netio PRIVATE src/platform/probe_other.cpp)
endif()
set_target_properties(_netio PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(APPLE)
    target_link_options(_netio PRIVATE "LINKER:-exported_symbol,_PyInit__netio")
endif()
install(TARGETS _netio LIBRARY DESTINATION caliper COMPONENT python)
