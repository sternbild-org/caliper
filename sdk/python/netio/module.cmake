# The wheel and standalone sender must register the same Python methods.
set(netio_src "${CMAKE_CURRENT_LIST_DIR}/../src")
nanobind_add_module(_netio NB_STATIC "${netio_src}/_netio.cpp")
target_link_libraries(_netio PRIVATE caliper_sender)
# The wire protocol uses std::optional and std::variant from C++17.
set_target_properties(_netio PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Only the Linux binding probes the adapter for shared CUDA slots.
    target_sources(_netio PRIVATE "${netio_src}/platform/probe_linux.cpp")
    target_link_libraries(_netio PRIVATE caliper_device ${CMAKE_DL_LIBS})
else()
    target_sources(_netio PRIVATE "${netio_src}/platform/probe_other.cpp")
endif()
if(APPLE)
    # Python loads the initialization symbol. Keep the linked C++ symbols private.
    target_link_options(_netio PRIVATE "LINKER:-exported_symbol,_PyInit__netio")
endif()
