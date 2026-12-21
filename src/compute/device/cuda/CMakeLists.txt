# The driver ships with the device. A host without it can still use CPU tensors.
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()
caliper_register_adapter(cuda.cpp cuda_driver.cpp cuda_storage.cpp)
target_link_libraries(${device_target} PRIVATE ${CMAKE_DL_LIBS})

if(WIN32)
    # Embed the published kernels because the desktop package has no toolkit.
    set(ptx "${CMAKE_CURRENT_SOURCE_DIR}/kernels/cmap_direct.ptx")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ptx}")
    file(READ "${ptx}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
    # The driver accepts PTX source as a null-terminated string.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cmap_direct_ptx.h" CONTENT
        "static const unsigned char kCmapDirectPtx[] = {${bytes}0x00};\n")
    target_sources(${device_target} PRIVATE interop_win.cpp)
    target_include_directories(${device_target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Only the graphics producer needs the Vulkan file descriptor exporter.
if(CALIPER_WITH_VULKAN AND NOT WIN32)
    add_library(caliper_cuda_storage STATIC cuda_pool.cpp)
    target_link_libraries(caliper_cuda_storage PUBLIC ${device_target} volk::volk)
    set_target_properties(caliper_cuda_storage PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
endif()
