# The driver ships with the device. A host without it can still use CPU tensors.
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()
caliper_register_adapter(cuda.cpp cuda_driver.cpp cuda_kernels.cpp cuda_storage.cpp)
target_link_libraries(${device_target} PRIVATE ${CMAKE_DL_LIBS})

# Embed the published kernels because the desktop package has no toolkit.
function(_caliper_embed_kernel kernel symbol)
    set(ptx "${CMAKE_CURRENT_SOURCE_DIR}/kernels/${kernel}.ptx")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ptx}")
    file(READ "${ptx}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
    # The driver accepts PTX source as a null-terminated string.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${kernel}_ptx.h" CONTENT
        "static const unsigned char ${symbol}[] = {${bytes}0x00};\n")
    # The offline build compiles this source to the PTX above. The host
    # target lists it as an input without a CUDA compiler.
    set_source_files_properties(kernels/${kernel}.cu TARGET_DIRECTORY ${device_target}
        PROPERTIES HEADER_FILE_ONLY TRUE)
    target_sources(${device_target} PRIVATE kernels/${kernel}.cu)
endfunction()
_caliper_embed_kernel(cmap_direct kCmapDirectPtx)
target_include_directories(${device_target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

if(WIN32)
    target_sources(${device_target} PRIVATE platform/interop_win.cpp platform/host_pages_win.cpp platform/driver_win.cpp)
else()
    _caliper_embed_kernel(expand_u8 kExpandU8Ptx)
    target_sources(${device_target} PRIVATE cuda_interop.cpp platform/interop_linux.cpp
        platform/host_pages_linux.cpp platform/driver_linux.cpp)
endif()

if(BUILD_TESTS)
    caliper_module_tests(device_cuda SOURCES tests/test_cuda_storage.cpp LIBS caliper_device)
    set_tests_properties(caliper_device_cuda_tests PROPERTIES SKIP_RETURN_CODE 77)
    if(WIN32)
        # The handle cases use the owner of a Win32 handle from the graphics layer.
        target_sources(caliper_device_cuda_tests PRIVATE tests/platform/test_cuda_storage_win.cpp)
        target_link_libraries(caliper_device_cuda_tests PRIVATE caliper_gfx)
    else()   # the Windows package has no producer, thus nothing there loads NVRTC
        target_sources(caliper_device_cuda_tests PRIVATE tests/test_cuda_kernels.cpp)
    endif()
    # The device cases stop a kernel with a fault, thus no other entry runs beside them.
    if(CALIPER_TEST_VULKAN_CUDA AND NOT WIN32)
        target_compile_definitions(caliper_device_cuda_tests PRIVATE CALIPER_TEST_CUDA_DEVICE)
        set_tests_properties(caliper_device_cuda_tests PROPERTIES RUN_SERIAL TRUE RESOURCE_LOCK gpu)
        set_property(TEST caliper_device_cuda_tests APPEND PROPERTY LABELS spark)
    endif()
endif()
