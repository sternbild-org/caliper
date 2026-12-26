include(colormaps/targets.cmake)

if(NOT BUILD_TESTS)
    return()
endif()

# The recording backend validates generated layouts without a device.
caliper_module_tests(recording SOURCES ../../tests/interface/test_gfx_layer.cpp
    LIBS caliper_gfx caliper_colormaps)
caliper_module_tests(colormaps SOURCES ../../tests/interface/test_colormap_keys.cpp
    LIBS caliper_colormaps caliper_wire)
if(WIN32)
    add_library(caliper_test_load STATIC ../../tests/interface/platform/load_win.cpp)
else()
    add_library(caliper_test_load STATIC ../../tests/interface/platform/load_posix.cpp)
endif()
target_link_libraries(caliper_colormaps_tests PRIVATE caliper_test_load)

# caliper_shader_tests: the generated shader programs (src/gpu/shaders/generated) on
# Metal, headless. Every MSL program compiles and every entry and checked pair becomes a
# pipeline, and the colormap by keys matches map_f32_to_rgba8 byte for byte on its boundary
# cases. Skips (77) without a Metal device, as the gfx suite does.
if(APPLE)
    add_executable(caliper_shader_tests
        shaders/tests/shaders_metal.mm)
    target_include_directories(caliper_shader_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(caliper_shader_tests PRIVATE caliper_test_support caliper_colormaps
        "-framework Metal" "-framework Foundation")
    set_source_files_properties(shaders/tests/shaders_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    # The Metal fixture owns Objective-C objects with ARC and uses C++17
    # string views. The gpu lock serializes access to the same device.
    set_target_properties(caliper_shader_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_shader_tests COMMAND caliper_shader_tests)
    set_tests_properties(caliper_shader_tests PROPERTIES LABELS "gfx" TIMEOUT 0 SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)
endif()

# caliper_wgsl_tests: the runtime WGSL compiler (tools/shaders/caliper-wgsl) through its C
# interface: one valid compute program validates and translates to MSL and SPIR-V, built-in
# programs translate byte for byte as the developer-time driver did, invalid sources fail with
# their message and place, and a caught panic returns an error. The panic check runs only when
# CALIPER_WGSL_HAS_TEST_HOOKS is ON, that is, for a library built from source with the test
# hooks; a prebuilt library has no panic hook. No GPU. Labelled wgsl; without
# the library (cmake/CaliperWgsl.cmake) the test reports a skip.
if(TARGET caliper::wgsl)
    add_executable(caliper_wgsl_tests ../../tests/commands/wgsl_tests.cpp)
    target_include_directories(caliper_wgsl_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests)
    target_link_libraries(caliper_wgsl_tests PRIVATE caliper_test_support caliper::wgsl)
    set_target_properties(caliper_wgsl_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(CALIPER_WGSL_HAS_TEST_HOOKS)
        target_compile_definitions(caliper_wgsl_tests PRIVATE CALIPER_WGSL_TEST_HOOKS)
    endif()
    add_test(NAME caliper_wgsl_tests COMMAND caliper_wgsl_tests)
else()
    add_test(NAME caliper_wgsl_tests COMMAND ${CMAKE_COMMAND} -E echo "caliper_wgsl_tests skipped: no caliper_wgsl library")
    set_tests_properties(caliper_wgsl_tests PROPERTIES SKIP_REGULAR_EXPRESSION "skipped: no caliper_wgsl library")
endif()
set_tests_properties(caliper_wgsl_tests PROPERTIES LABELS "wgsl" TIMEOUT 0)
if(TARGET caliper_wgsl_tests)
    caliper_headless_test(caliper_wgsl_tests)
endif()

if(APPLE AND TARGET caliper::wgsl)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_wgsl_cases "${CMAKE_SOURCE_DIR}/tests/commands/wgsl_host")
    add_executable(caliper_wgsl_metal_tests "${_wgsl_cases}/metal.mm")
    target_include_directories(caliper_wgsl_metal_tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
    target_link_libraries(caliper_wgsl_metal_tests PRIVATE caliper_test_support caliper::wgsl
        nlohmann_json::nlohmann_json "-framework Metal" "-framework Foundation")
    target_compile_options(caliper_wgsl_metal_tests PRIVATE -fobjc-arc)
    set_target_properties(caliper_wgsl_metal_tests PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_wgsl_metal
        COMMAND ${Python3_EXECUTABLE} -Es "${_wgsl_cases}/metal.py" $<TARGET_FILE:caliper_wgsl_metal_tests>)
    # The test opens the default device. Follow the GPU skip convention of gpu_skip.h.
    set_tests_properties(caliper_wgsl_metal PROPERTIES LABELS "wgsl" SKIP_RETURN_CODE 77 RESOURCE_LOCK gpu)
endif()

# caliper_wgsl_host: the CUDA kernels of the same library, compiled for the processor with the
# address and undefined-behavior sanitizers (tests/commands/wgsl_host/host.py). It runs
# each program of the set and compares the defined results. Only Linux runs a program as a CUDA
# kernel, thus only Linux has the entry. No GPU and no CUDA toolkit.
if(TARGET caliper::wgsl AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME caliper_wgsl_host
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/commands/wgsl_host/host.py
                $<TARGET_FILE:caliper_wgsl> ${CMAKE_CURRENT_BINARY_DIR}/wgsl-host)
    set_tests_properties(caliper_wgsl_host PROPERTIES LABELS "wgsl" TIMEOUT 0
        ENVIRONMENT "CXX=${CMAKE_CXX_COMPILER}")
    # caliper_wgsl_devices: the same programs as CUDA kernels and through Vulkan, on one GPU.
    if(CALIPER_TEST_VULKAN_CUDA)
        add_executable(caliper_wgsl_device_tests ../../tests/commands/wgsl_host/devices.cpp)
        target_link_libraries(caliper_wgsl_device_tests PRIVATE caliper_gfx caliper_device caliper::wgsl volk::volk)
        add_test(NAME caliper_wgsl_devices
            COMMAND ${Python3_EXECUTABLE} -Es ${CMAKE_SOURCE_DIR}/tests/commands/wgsl_host/devices.py
                    $<TARGET_FILE:caliper_wgsl> $<TARGET_FILE:caliper_wgsl_device_tests> ${CMAKE_CURRENT_BINARY_DIR}/wgsl-devices)
        set_tests_properties(caliper_wgsl_devices PROPERTIES LABELS "wgsl;spark" TIMEOUT 0 RESOURCE_LOCK gpu
            ENVIRONMENT "CXX=${CMAKE_CXX_COMPILER}")
    endif()
endif()
