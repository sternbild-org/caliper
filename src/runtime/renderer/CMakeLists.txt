# The Linux session and its offscreen renderer share the producer's Vulkan device.
add_library(caliper_vulkan_slot STATIC vulkan_slot.cpp)
target_link_libraries(caliper_vulkan_slot PUBLIC caliper_gfx volk::volk caliper_live_posix
    PRIVATE caliper_colormaps caliper_device)
target_compile_features(caliper_vulkan_slot PUBLIC cxx_std_17)
set_target_properties(caliper_vulkan_slot PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BUILD_TESTS AND USE_CUDA AND TARGET CUDA::cudart AND CALIPER_TEST_VULKAN_CUDA)
    add_executable(caliper_vulkan_slot_tests
        ${CMAKE_SOURCE_DIR}/tests/acceptance/gfx/vulkan_slot.cpp
    )
    target_link_libraries(caliper_vulkan_slot_tests PRIVATE caliper_vulkan_slot caliper_sha256 CUDA::cudart)
    if(CALIPER_ACCEPTANCE_PYTHON)
        add_test(NAME caliper_vulkan_slot_acceptance
            COMMAND "${CALIPER_ACCEPTANCE_PYTHON}" "${CMAKE_SOURCE_DIR}/tests/acceptance/gfx/vulkan_slot.py"
                    "$<TARGET_FILE:caliper_vulkan_slot_tests>")
        # The GPU and MNIST cache are shared. Wait for the driver to finish.
        set_tests_properties(caliper_vulkan_slot_acceptance PROPERTIES
            LABELS "gfx;acceptance;spark" RESOURCE_LOCK "gpu;mnist" TIMEOUT 0 SKIP_RETURN_CODE 77
            ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
    endif()
endif()

# The producer wheel and the session reader do not link GLFW or ImGui.
if(NOT SKBUILD)
    add_library(caliper_vulkan_backend STATIC
        platform/linux_vulkan.cpp
        platform/vulkan_display_binding_linux.cpp
        platform/vulkan_frame_readback_linux.cpp
        platform/vulkan_frame_submission_linux.cpp
        platform/vulkan_ui_textures_linux.cpp
        platform/vulkan_capture_request_linux.cpp
        ../live/live_vulkan.cpp
        vulkan_display.cpp
        vulkan_tensors.cpp
        ${CALIPER_IMGUI_VULKAN_SOURCE})
    target_compile_definitions(caliper_vulkan_backend
        PUBLIC CALIPER_HAVE_VULKAN=1
        PRIVATE IMGUI_IMPL_VULKAN_USE_VOLK)
    target_link_libraries(caliper_vulkan_backend
        PUBLIC caliper_vulkan_slot
        PRIVATE caliper_device caliper_tensor_extent caliper_colormaps
                caliper::ui_stack imgui_backends glfw)
    target_include_directories(caliper_vulkan_backend PRIVATE ${CMAKE_SOURCE_DIR}/src)
    set_target_properties(caliper_vulkan_backend PROPERTIES POSITION_INDEPENDENT_CODE ON)

    # Only the Metal storage implementation needs Objective-C++.
    set_source_files_properties("${CALIPER_LIVE_NET_SOURCE}"
        TARGET_DIRECTORY libcaliper PROPERTIES LANGUAGE CXX)
    target_sources(libcaliper PRIVATE
        platform/backend_linux.cpp
        ${CALIPER_LIVE_ATTACH_SOURCES}
        ../live/platform/viewer_linux.cpp
        ${CALIPER_LIVE_NET_SOURCE})
    target_link_libraries(libcaliper PUBLIC caliper_vulkan_backend)
endif()

if(BUILD_TESTS AND CALIPER_TEST_VULKAN_CUDA AND TARGET caliper::wgsl)
    add_executable(caliper_vulkan_graphics_tests ${CMAKE_SOURCE_DIR}/tests/interface/gfx/vulkan_graphics.cpp)
    target_link_libraries(caliper_vulkan_graphics_tests PRIVATE
        caliper_gfx caliper_device caliper::wgsl volk::volk)
    if(TARGET caliper_draw_host)
        target_link_libraries(caliper_vulkan_graphics_tests PRIVATE caliper_draw_host)
    endif()
    add_test(NAME caliper_vulkan_graphics_tests COMMAND caliper_vulkan_graphics_tests)
    set_tests_properties(caliper_vulkan_graphics_tests PROPERTIES
        LABELS "gfx;spark" RESOURCE_LOCK gpu ENVIRONMENT "VK_LAYER_VALIDATE_SYNC=1")
endif()
