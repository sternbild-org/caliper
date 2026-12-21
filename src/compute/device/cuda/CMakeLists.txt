# The driver ships with the device. A host without it can still use CPU tensors.
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()
caliper_register_adapter(cuda.cpp cuda_driver.cpp cuda_storage.cpp)
target_link_libraries(${device_target} PRIVATE ${CMAKE_DL_LIBS})

# The storage cases use the producer harness and its graphics fixtures.
if(BUILD_TESTS AND (WIN32 OR CALIPER_WITH_VULKAN))
    set_property(TARGET ${device_target} APPEND PROPERTY producer_tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cuda_storage.cpp")
endif()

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

# Linux builds can use the toolkit declarations. The Windows package
# includes no toolkit. Both platforms resolve driver symbols at runtime.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_path(nvml_include nvml.h HINTS ${CUDAToolkit_INCLUDE_DIRS})
    if(nvml_include)
        target_include_directories(${device_target} PRIVATE "${nvml_include}")
    endif()
endif()
if(WIN32 OR nvml_include)
    target_sources(${device_target} PRIVATE sensors.cpp)
    target_compile_definitions(${device_target} PRIVATE CALIPER_NVML)
endif()
