# The sandbox and producer use the runtime WGSL compiler when its library is present.
include(cmake/CaliperWgsl.cmake)

# The host, live reader and producer all use the device registry.
add_subdirectory(src/compute/device)

# The graphics layer of the renderer core (src/compute/gfx, gfx.h): its backend-neutral core
# (validation, handles, the uniform arena, frames, serials, readback) and the recording
# backend that the headless tests use. Portable C++17 with no graphics API and nothing
# Emscripten cannot compile, so the native backends, the tests and the WebAssembly views
# share it. On Apple the Metal backend of the layer is added below. The live views' scene view
# draws through the layer, and so do the browser views, through the layer's WebGPU backend
# (web/wasm, its own Emscripten project); the native renderers keep their own paths for now.
add_library(caliper_gfx STATIC
    src/compute/gfx/core.cpp
    src/compute/gfx/recording_backend.cpp
)
target_include_directories(caliper_gfx PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(caliper_gfx PUBLIC caliper::sdk PRIVATE caliper_system)
set_target_properties(caliper_gfx PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
if(APPLE)
    # The layer's Metal backend, Objective-C++ with ARC, on the renderer's device and queue.
    target_sources(caliper_gfx PRIVATE src/compute/gfx/metal_backend.mm)
    set_source_files_properties(src/compute/gfx/metal_backend.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_gfx PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_link_libraries(caliper_gfx PUBLIC "-framework Metal" "-framework Foundation")

    if(BUILD_TESTS)
        # The weak buffer references need ARC and the same Objective-C++ standard as the backend.
        add_executable(caliper_gfx_metal_tests src/compute/gfx/tests/test_metal_backend.mm)
        target_include_directories(caliper_gfx_metal_tests PRIVATE tests)
        target_link_libraries(caliper_gfx_metal_tests PRIVATE caliper_gfx caliper_test_support)
        set_target_properties(caliper_gfx_metal_tests PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
        target_compile_options(caliper_gfx_metal_tests PRIVATE -fobjc-arc)
        add_test(NAME caliper_gfx_metal_tests COMMAND caliper_gfx_metal_tests)
        # Wait for queue completion without a deadline. The GPU test main returns 77 without a device.
        set_tests_properties(caliper_gfx_metal_tests PROPERTIES LABELS "gfx;module" TIMEOUT 0
            SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)
    endif()
elseif(WIN32)
    # The Vulkan Win32 implementation keeps <windows.h> out of the graphics header.
    target_sources(caliper_gfx PRIVATE src/compute/gfx/platform/vulkan_win32.cpp)
    # Volk supplies the entry points. The platform header needs native handle types.
    set_source_files_properties(src/compute/gfx/platform/vulkan_win32.cpp PROPERTIES
        COMPILE_DEFINITIONS "VK_USE_PLATFORM_WIN32_KHR;WIN32_LEAN_AND_MEAN;NOMINMAX")
    target_compile_definitions(caliper_gfx PUBLIC VK_NO_PROTOTYPES)
    target_link_libraries(caliper_gfx PUBLIC Vulkan::Headers PRIVATE volk::volk caliper_device)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The compute backend of the producer. It reaches CUDA through the device adapter only.
    target_sources(caliper_gfx PRIVATE src/compute/gfx/cuda_backend.cpp)
    if(BUILD_TESTS)
        # The cases give the backend an adapter that records each launch, thus they need no device.
        caliper_module_tests(gfx_cuda SOURCES src/compute/gfx/tests/test_cuda_backend.cpp
            LIBS caliper_gfx caliper_device)
    endif()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/live/audio.cmake")

# POSIX session client and reader. The headless tests link this without the app
# or viewer.
if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(APPLE)
        set(_live_os mac)
    else()
        set(_live_os linux)
    endif()
    add_library(caliper_live_posix OBJECT
        src/compute/live/discovery.cpp
        src/compute/live/live_client.cpp
        src/compute/live/live_reader_control.cpp
        src/compute/live/live_run.cpp
        src/compute/live/live_run_reclamation.cpp
        src/compute/live/live_socket.cpp
        src/compute/live/live_stream_discovery.cpp
        src/compute/live/live_view_mapping.cpp
        src/compute/live/live_view_segment_check.cpp
        src/compute/live/platform/discovery_${_live_os}.cpp
        src/compute/live/platform/live_socket_${_live_os}.cpp
        src/compute/live/platform/live_stream_discovery_${_live_os}.cpp
        src/compute/live/platform/process_identity_${_live_os}.cpp
        src/compute/live/platform/publication_${_live_os}.cpp
        src/compute/live/shared_source.cpp)
    if(NOT APPLE)
        target_sources(caliper_live_posix PRIVATE src/compute/live/platform/reader_linux.cpp)
    endif()
    target_link_libraries(caliper_live_posix PUBLIC
        caliper::sdk caliper_app_paths caliper_net caliper_audio_config caliper_device)
    set_target_properties(caliper_live_posix PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
endif()

# The sandbox also serves the producer without a builder or a UI engine.
if(CALIPER_WITH_BUILDER)
    caliper_fetch_nlohmann_json()
    add_subdirectory(src/compute/programs)
endif()
add_subdirectory(src/compute/producer)

if(BUILD_TESTS)
    if(TARGET caliper_live_posix)
        add_executable(caliper_live_posix_tests
            src/compute/live/tests/test_discovery.cpp
            src/compute/live/tests/test_live_posix.cpp
            src/compute/live/tests/test_live_reader_control.cpp
            src/compute/live/tests/test_live_run_reclamation.cpp
            src/compute/live/tests/test_live_stream_discovery.cpp
            src/compute/live/tests/test_live_view_mapping.cpp
            src/compute/live/tests/test_live_view_segment_check.cpp
            src/compute/live/tests/test_shared_source.cpp
            tests/support/platform/stream_file_${_live_os}.cpp)
        target_include_directories(caliper_live_posix_tests PRIVATE tests)
        target_link_libraries(caliper_live_posix_tests PRIVATE
            caliper_live_posix caliper_test_support)
        set_target_properties(caliper_live_posix_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # The reach check reads the source paths of these local device tests.
            target_sources(caliper_live_posix_tests PRIVATE
                "${CMAKE_SOURCE_DIR}/src/compute/live/tests/platform/test_live_linux.cpp"
                "${CMAKE_SOURCE_DIR}/src/compute/live/tests/platform/test_live_cuda_linux.cpp")
            # The Python writer test loads this host function beside the POSIX reader.
            add_library(caliper_live_writer_hold MODULE tests/support/live_writer_hold.c)
            add_dependencies(caliper_live_posix_tests caliper_live_writer_hold)
            target_link_options(caliper_live_posix_tests PRIVATE "LINKER:--wrap=posix_fallocate")
            if(USE_CUDA AND CUDAToolkit_NVCC_EXECUTABLE AND TARGET CUDA::cudart)
                # Only this test needs a kernel. The POSIX reader and wheel
                # still build without the CUDA compiler, headers or runtime.
                # The rule passes the configured CUDA flags and host compiler.
                separate_arguments(_live_cuda_flags UNIX_COMMAND "${CMAKE_CUDA_FLAGS}")
                if(CMAKE_CUDA_HOST_COMPILER)
                    list(APPEND _live_cuda_flags -ccbin "${CMAKE_CUDA_HOST_COMPILER}")
                endif()
                set(_live_kernel "${CMAKE_CURRENT_BINARY_DIR}/live_cuda.o")
                add_custom_command(OUTPUT "${_live_kernel}"
                    COMMAND "${CUDAToolkit_NVCC_EXECUTABLE}" ${_live_cuda_flags} -c -Xcompiler=-fPIC
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/live_cuda.cu" -o "${_live_kernel}"
                    DEPENDS tests/support/live_cuda.cu VERBATIM)
                target_sources(caliper_live_posix_tests PRIVATE "${_live_kernel}")
                target_link_libraries(caliper_live_posix_tests PRIVATE CUDA::cudart)
            else()
                # The CUDA reader needs the kernel. Without the CUDA toolkit the
                # target lists its source as an input that no rule compiles.
                set_source_files_properties(
                    "${CMAKE_SOURCE_DIR}/src/compute/live/tests/platform/test_live_cuda_linux.cpp"
                    PROPERTIES HEADER_FILE_ONLY TRUE)
                # Only the Linux command parser accepts --read-cuda.
                target_sources(caliper_live_posix_tests PRIVATE src/compute/live/tests/platform/reader_no_cuda_linux.cpp)
            endif()
        else()
            target_sources(caliper_live_posix_tests PRIVATE src/compute/live/tests/platform/test_live_mac.cpp)
        endif()
        add_test(NAME caliper_live_posix_tests COMMAND caliper_live_posix_tests)
        set_tests_properties(caliper_live_posix_tests PROPERTIES TIMEOUT 0 RESOURCE_LOCK gpu SKIP_RETURN_CODE 77)
        if(CALIPER_TEST_VULKAN_CUDA)
            # The hosted POSIX build cannot exercise the CUDA reader.
            set_tests_properties(caliper_live_posix_tests PROPERTIES LABELS "spark")
        endif()
        caliper_headless_test(caliper_live_posix_tests KEEP_MAC)
    endif()

endif()
