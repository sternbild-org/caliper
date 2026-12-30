# Both endpoints import external memory through the renderer's Volk dispatch.
target_sources(caliper-instrument-host PRIVATE ${_surface_dir}/platform/child_linux.cpp)
target_sources(caliper_shared_surface PRIVATE ${_surface_dir}/platform/shared_surface_linux.cpp)
target_sources(caliper_surface PRIVATE ${_surface_dir}/platform/surface_linux.cpp)
target_compile_definitions(caliper_shared_surface PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
target_link_libraries(caliper_shared_surface PUBLIC volk::volk)

# This fixture needs the CUDA toolkit and a device that supports both CUDA and Vulkan interop.
if(BUILD_TESTS AND CALIPER_TEST_VULKAN_CUDA AND TARGET CUDA::cudart AND TARGET doctest::doctest)
    add_subdirectory(${CMAKE_SOURCE_DIR}/tests/support/fixtures/device_tensor
        ${CMAKE_BINARY_DIR}/tests/support/fixtures/device_tensor)
    add_executable(caliper_instrument_surface_tests
        ${CMAKE_SOURCE_DIR}/tests/interface/test_instrument_surface_linux.cpp
        ${CMAKE_SOURCE_DIR}/tests/support/test_main.cpp)
    target_link_libraries(caliper_instrument_surface_tests PRIVATE
        caliper_test_support caliper_shared_surface caliper_process_services caliper_device caliper_test_run_marker
        CUDA::cudart)
    target_include_directories(caliper_instrument_surface_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests)
    target_compile_definitions(caliper_instrument_surface_tests PRIVATE
        CALIPER_TEST_INSTRUMENT_HOST="$<TARGET_FILE:caliper-instrument-host>"
        CALIPER_TEST_INSTRUMENTS_DIR="${CMAKE_BINARY_DIR}/instruments"
        CALIPER_TEST_FIXTURES_DIR="${CMAKE_BINARY_DIR}/device-test-instruments")
    set_target_properties(caliper_instrument_surface_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    add_dependencies(caliper_instrument_surface_tests caliper-instrument-host hello_world device_tensor_instrument)
    add_test(NAME caliper_instrument_surface_tests COMMAND caliper_instrument_surface_tests)
    # The stores of the service lane go to a work folder, never the user's app data. The
    # validation layer also checks synchronization, as for caliper_vulkan_graphics_tests.
    set_tests_properties(caliper_instrument_surface_tests PROPERTIES LABELS "gpu;spark" RESOURCE_LOCK gpu TIMEOUT 0
        ENVIRONMENT "CALIPER_DATA_DIR=${CMAKE_BINARY_DIR}/tests/app-data/caliper_instrument_surface_tests;VK_LAYER_VALIDATE_SYNC=1;VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true")
endif()
