# Test suites for the Caliper C++ sending library (Caliper::Caliper).

set(_cpp_test_scratch "${CMAKE_CURRENT_BINARY_DIR}/scratch")
file(MAKE_DIRECTORY "${_cpp_test_scratch}")

# The portable format tests need no canvas or embed runtime.
add_executable(caliper_cpp_wire_tests test_cpp_wire.cpp test_cpp_program_rate.cpp test_png.cpp test_rgba_image.cpp)
target_link_libraries(caliper_cpp_wire_tests PRIVATE Caliper::Caliper caliper_net caliper_test_support)
target_include_directories(caliper_cpp_wire_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/sdk/c/include
    ${CMAKE_SOURCE_DIR}/sdk/cpp/src             # program_rate.h
)
target_compile_definitions(caliper_cpp_wire_tests PRIVATE
    CALIPER_WIRE_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/support/fixtures/wire_v3"
)
set_target_properties(caliper_cpp_wire_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(APPLE OR UNIX)
    set_target_properties(caliper_cpp_wire_tests PROPERTIES BUILD_RPATH "$<TARGET_FILE_DIR:caliper_cpp>")
endif()
add_test(NAME caliper_cpp_wire_tests COMMAND caliper_cpp_wire_tests)
set_tests_properties(caliper_cpp_wire_tests PROPERTIES LABELS "cpp;wire" TIMEOUT 0)
caliper_headless_test(caliper_cpp_wire_tests)
if(WIN32)
    add_custom_command(TARGET caliper_cpp_wire_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:caliper_cpp> $<TARGET_FILE_DIR:caliper_cpp_wire_tests>
        COMMENT "Copying caliper_cpp.dll next to caliper_cpp_wire_tests")
    set_tests_properties(caliper_cpp_wire_tests PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:caliper_cpp>")
endif()

# 2. Core sending tests (otool isolation, local shm, serve, Hub connect, data views, scenes, controls)
add_executable(caliper_cpp_sending_tests test_cpp_sending.cpp test_cpp_audio.cpp)
target_link_libraries(caliper_cpp_sending_tests PRIVATE Caliper::Caliper caliper_net caliper_test_support)
get_target_property(_cpp_host caliper_cpp CALIPER_CPP_HOST)
set(_host_tests "${CMAKE_CURRENT_SOURCE_DIR}/platform")
target_link_libraries(caliper_cpp_sending_tests PRIVATE caliper_system)
target_include_directories(caliper_cpp_sending_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_sources(caliper_cpp_sending_tests PRIVATE "${_host_tests}/test_sending_${_cpp_host}.cpp")
if(UNIX)
    target_include_directories(caliper_cpp_sending_tests PRIVATE "${CMAKE_SOURCE_DIR}/examples")
    if(APPLE)
        target_sources(caliper_cpp_sending_tests PRIVATE "${CMAKE_SOURCE_DIR}/examples/mnist/platform/attach_mac.cpp")
    else()
        target_sources(caliper_cpp_sending_tests PRIVATE "${CMAKE_SOURCE_DIR}/examples/mnist/platform/attach_other.cpp")
    endif()
    target_sources(caliper_cpp_sending_tests PRIVATE "${_host_tests}/test_sending_posix.cpp"
        "${_host_tests}/test_sending_data_views_posix.cpp"
        "${_host_tests}/test_sending_local_views_posix.cpp"
        "${_host_tests}/test_sending_scene_posix.cpp"
        "${_host_tests}/test_sending_selection_posix.cpp"
        "${_host_tests}/test_call_epoch_posix.cpp"
        "${_host_tests}/test_audio_posix.cpp")
    # The tests read a local session as a viewer does.
    target_link_libraries(caliper_cpp_sending_tests PRIVATE caliper_live_posix)
    target_sources(caliper_cpp_wire_tests PRIVATE "${_host_tests}/test_wire_posix.cpp")
endif()
target_include_directories(caliper_cpp_sending_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/sdk/cpp/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/sdk/cpp/src
    ${CMAKE_SOURCE_DIR}/sdk/c/include
    ${CMAKE_SOURCE_DIR}/sdk/instrument/include
)
target_compile_definitions(caliper_cpp_sending_tests PRIVATE
    CALIPER_CPP_LIB_PATH="$<TARGET_FILE:caliper_cpp>"
    CALIPER_CPP_TEST_SCRATCH_DIR="${_cpp_test_scratch}"
)
set_target_properties(caliper_cpp_sending_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
if(APPLE OR UNIX)
    set_target_properties(caliper_cpp_sending_tests PROPERTIES BUILD_RPATH "$<TARGET_FILE_DIR:caliper_cpp>")
endif()
add_test(NAME caliper_cpp_sending_tests COMMAND caliper_cpp_sending_tests)
set_tests_properties(caliper_cpp_sending_tests PROPERTIES LABELS "cpp;sending" TIMEOUT 0)
add_test(NAME caliper_cpp_audio_tests COMMAND caliper_cpp_sending_tests --test-suite=audio)
set_tests_properties(caliper_cpp_audio_tests PROPERTIES LABELS "cpp;sending;audio" TIMEOUT 0)
caliper_headless_test(caliper_cpp_sending_tests KEEP_MAC TESTS caliper_cpp_sending_tests caliper_cpp_audio_tests)
if(WIN32)
    add_custom_command(TARGET caliper_cpp_sending_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:caliper_cpp> $<TARGET_FILE_DIR:caliper_cpp_sending_tests>
        COMMENT "Copying caliper_cpp.dll next to caliper_cpp_sending_tests")
    set_tests_properties(caliper_cpp_sending_tests PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:caliper_cpp>")
endif()

# 2b. Run control and selection publish order at the ControlsState transport hooks. ControlsState is internal to
# caliper_cpp (hidden symbols), thus the test compiles it from source and links only caliper_net.
add_executable(caliper_cpp_controls_tests test_cpp_controls.cpp ${CMAKE_SOURCE_DIR}/sdk/cpp/src/controls_state.cpp)
target_link_libraries(caliper_cpp_controls_tests PRIVATE caliper_net caliper_test_support)
target_include_directories(caliper_cpp_controls_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/sdk/cpp/src
    ${CMAKE_SOURCE_DIR}/sdk/cpp/include
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/sdk/c/include
)
set_target_properties(caliper_cpp_controls_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME caliper_cpp_controls_tests COMMAND caliper_cpp_controls_tests)
set_tests_properties(caliper_cpp_controls_tests PROPERTIES LABELS "cpp;sending" TIMEOUT 0)
caliper_headless_test(caliper_cpp_controls_tests)

# 3. The sender must load its producer only after the first program arrives.
if((APPLE AND TARGET caliper_producer_shared) OR
   (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CALIPER_BUILD_core AND CALIPER_WITH_VULKAN
    AND CALIPER_TEST_VULKAN_CUDA AND TARGET CUDA::cudart))
    add_executable(caliper_cpp_producer_tests test_cpp_producer.cpp)
    target_link_libraries(caliper_cpp_producer_tests PRIVATE
        Caliper::Caliper caliper_net caliper_sha256 caliper_test_support)
    if(APPLE)
        target_sources(caliper_cpp_producer_tests PRIVATE platform/producer_input_mac.cpp test_metal_buf.mm)
        set_source_files_properties(test_metal_buf.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        add_dependencies(caliper_cpp_producer_tests caliper_producer_shared)
        target_link_libraries(caliper_cpp_producer_tests PRIVATE "-framework Metal" "-framework Foundation")
    else()
        target_sources(caliper_cpp_producer_tests PRIVATE platform/producer_input_linux.cpp)
        target_link_libraries(caliper_cpp_producer_tests PRIVATE caliper_picture_buffer)
    endif()
    target_include_directories(caliper_cpp_producer_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/sdk/c/include
    )
    set_target_properties(caliper_cpp_producer_tests PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
        OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON
        BUILD_RPATH "$<TARGET_FILE_DIR:caliper_cpp>"
    )
    add_test(NAME caliper_cpp_producer_tests COMMAND caliper_cpp_producer_tests)
    set_tests_properties(caliper_cpp_producer_tests PROPERTIES
        LABELS "cpp;producer;gpu"
        TIMEOUT 0
        RUN_SERIAL TRUE
        RESOURCE_LOCK "gpu"
        SKIP_RETURN_CODE 77
    )
    if(NOT APPLE)
        set_property(TEST caliper_cpp_producer_tests APPEND PROPERTY LABELS spark)
    endif()
endif()

# 4. Header-only LibTorch adapter & caliper::watch() tests
if(CALIPER_WITH_TORCH)
    add_executable(caliper_cpp_torch_tests
        test_cpp_torch.cpp
        test_cpp_audio.cpp
    )
    target_compile_definitions(caliper_cpp_torch_tests PRIVATE CALIPER_TEST_WITH_TORCH=1)
    # RecordFunction has an extra inputs_valid_ member without NDEBUG. A
    # release-only LibTorch never sets it, even during a valid start callback.
    # Match the binary layout in this test. Doctest checks stay active.
    if(TARGET torch_cpu)
        get_target_property(_torch_configs torch_cpu IMPORTED_CONFIGURATIONS)
        if(_torch_configs STREQUAL "RELEASE")
            target_compile_definitions(caliper_cpp_torch_tests PRIVATE $<$<CONFIG:Debug>:NDEBUG>)
        endif()
    endif()
    target_link_libraries(caliper_cpp_torch_tests PRIVATE caliper_system)
    target_include_directories(caliper_cpp_torch_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
    target_sources(caliper_cpp_torch_tests PRIVATE "${_host_tests}/torch_audio_${_cpp_host}.cpp")
    if(UNIX)
        target_sources(caliper_cpp_torch_tests PRIVATE platform/torch_audio_posix.cpp platform/test_torch_posix.cpp)
        if(APPLE)
            target_sources(caliper_cpp_torch_tests PRIVATE platform/test_torch_mac.cpp)
        else()
            target_sources(caliper_cpp_torch_tests PRIVATE platform/test_torch_linux.cpp)
        endif()
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(caliper_cpp_torch_tests PRIVATE "${_host_tests}/torch_main_linux.cpp")
    else()
        target_sources(caliper_cpp_torch_tests PRIVATE "${_host_tests}/torch_main_desktop.cpp")
    endif()
    if(APPLE AND TARGET caliper_producer_shared)
        add_dependencies(caliper_cpp_torch_tests caliper_producer_shared)
    endif()
    target_link_libraries(caliper_cpp_torch_tests PRIVATE
        Caliper::Caliper
        caliper_net caliper_sha256
        caliper_test_support
        ${TORCH_LIBRARIES}
    )
    target_include_directories(caliper_cpp_torch_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/sdk/c/include
    )
    set_target_properties(caliper_cpp_torch_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    if(APPLE)
        set_target_properties(caliper_cpp_torch_tests PROPERTIES
            BUILD_RPATH "$<TARGET_FILE_DIR:caliper_cpp>;${LIBTORCH_DIR}/lib"
        )
    elseif(UNIX)
        set_target_properties(caliper_cpp_torch_tests PROPERTIES
            BUILD_RPATH "$<TARGET_FILE_DIR:caliper_cpp>;${LIBTORCH_DIR}/lib"
        )
    endif()
    add_test(NAME caliper_cpp_torch_tests COMMAND caliper_cpp_torch_tests)
    # The local CUDA gate exercises the Linux stream and slot reader.
    if(CALIPER_TEST_VULKAN_CUDA AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_tests_properties(caliper_cpp_torch_tests PROPERTIES LABELS "cpp;torch;gpu;spark")
    else()
        set_tests_properties(caliper_cpp_torch_tests PROPERTIES LABELS "cpp;torch;gpu")
    endif()
    set_tests_properties(caliper_cpp_torch_tests PROPERTIES
        TIMEOUT 0
        RUN_SERIAL TRUE
        RESOURCE_LOCK "gpu"
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_tests_properties(caliper_cpp_torch_tests PROPERTIES SKIP_RETURN_CODE 77)
        if(USE_CUDA AND TARGET CUDA::cudart AND CUDAToolkit_NVCC_EXECUTABLE AND
           TARGET caliper_live_posix_tests AND (TARGET torch_cuda OR TORCH_CUDA_LIBRARIES))
            add_dependencies(caliper_cpp_torch_tests caliper_live_posix_tests)
            target_sources(caliper_cpp_torch_tests PRIVATE platform/test_slot_reader_linux.cpp
                platform/mapped_slot_cuda_linux.cpp)
            # live.h needs SDK tensor types. Keep Caliper::Caliper first for caliper/caliper.hpp.
            target_link_libraries(caliper_cpp_torch_tests PRIVATE CUDA::cudart caliper::sdk caliper_device)
            target_compile_definitions(caliper_cpp_torch_tests PRIVATE
                CALIPER_CPP_CUDA_READER="$<TARGET_FILE:caliper_live_posix_tests>"
                CALIPER_CPP_TEST_SCRATCH_DIR="${_cpp_test_scratch}")
        else()
            # The Linux view case still checks copies without the CUDA reader.
            target_sources(caliper_cpp_torch_tests PRIVATE platform/mapped_slot_copy_linux.cpp)
        endif()
    endif()
    if(WIN32)
        add_custom_command(TARGET caliper_cpp_torch_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:caliper_cpp> $<TARGET_FILE_DIR:caliper_cpp_torch_tests>
            COMMENT "Copying caliper_cpp.dll next to caliper_cpp_torch_tests")
        set_tests_properties(caliper_cpp_torch_tests PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:caliper_cpp>")
    endif()
    if(MSVC)
        add_custom_command(TARGET caliper_cpp_torch_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DSRC_DIR=${LIBTORCH_DIR}/lib"
                "-DDST_DIR=$<TARGET_FILE_DIR:caliper_cpp_torch_tests>"
                -P "${CMAKE_SOURCE_DIR}/cmake/copy_torch_dlls.cmake"
            COMMENT "Copying PyTorch DLLs to caliper_cpp_torch_tests directory")
    endif()
endif()

# 5. Caliper::Embed C++17 RAII wrapper tests (offscreen, PNG export, live streaming, hidden window)
if(TARGET caliper_cpp_embed)
    set(_cpp_embed_test_sources test_cpp_embed.cpp test_core_attachment.cpp)
    if(APPLE)
        list(APPEND _cpp_embed_test_sources
            test_hidden_window_mac.mm
            test_metal_buf.mm
        )
        set_source_files_properties(
            test_hidden_window_mac.mm
            test_metal_buf.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
        )
    endif()

    add_executable(caliper_cpp_embed_tests ${_cpp_embed_test_sources})
    target_sources(caliper_cpp_embed_tests PRIVATE "${_host_tests}/test_embed_${_cpp_host}.cpp")
    target_link_libraries(caliper_cpp_embed_tests PRIVATE
        Caliper::Embed
        caliper_test_support
    )
    if(APPLE)
        target_link_libraries(caliper_cpp_embed_tests PRIVATE
            "-framework AppKit"
            "-framework Metal"
            "-framework Foundation"
        )
    endif()
    target_include_directories(caliper_cpp_embed_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_compile_definitions(caliper_cpp_embed_tests PRIVATE
        CALIPER_CPP_TEST_SCRATCH_DIR="${_cpp_test_scratch}"
        # Points and scenes both require the library pieces of the draw host.
        CALIPER_CPP_TEST_HAS_DRAW_HOST=$<TARGET_EXISTS:caliper_draw_host>
    )
    if(TARGET hello_world)
        add_dependencies(caliper_cpp_embed_tests hello_world)
        target_compile_definitions(caliper_cpp_embed_tests PRIVATE
            CALIPER_TEST_INSTRUMENTS_DIR="${CMAKE_BINARY_DIR}/instruments"
        )
    endif()
    set_target_properties(caliper_cpp_embed_tests PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
    )
    set(_embed_test_rpaths "$<TARGET_FILE_DIR:caliper_cpp>;$<TARGET_FILE_DIR:caliper_embed>")
    if(CALIPER_WITH_TORCH)
        list(APPEND _embed_test_rpaths "${LIBTORCH_DIR}/lib")
    endif()
    if(APPLE)
        set_target_properties(caliper_cpp_embed_tests PROPERTIES
            OBJCXX_STANDARD 17
            OBJCXX_STANDARD_REQUIRED ON
            BUILD_RPATH "${_embed_test_rpaths}"
        )
    elseif(UNIX)
        set_target_properties(caliper_cpp_embed_tests PROPERTIES
            BUILD_RPATH "${_embed_test_rpaths}"
        )
    endif()

    # CPU/ABI lifecycle tests run unconditionally without GPU skip masking so a
    # failure in embed/abi can never be masked as Skipped on a GPU-less runner.
    add_test(NAME caliper_cpp_embed_abi_tests
        COMMAND caliper_cpp_embed_tests -tc=embed/abi*
    )
    set_tests_properties(caliper_cpp_embed_abi_tests PROPERTIES
        LABELS "cpp;embed"
        TIMEOUT 0
        ENVIRONMENT "CALIPER_DATA_DIR=${_cpp_test_scratch}/embed_abi_app_data"
    )

    add_test(NAME caliper_cpp_embed_tests
        COMMAND caliper_cpp_embed_tests -tc=embed/offscreen*,embed/live-*,embed/window-*
    )
    set_tests_properties(caliper_cpp_embed_tests PROPERTIES
        LABELS "cpp;embed;gpu"
        TIMEOUT 0
        RUN_SERIAL TRUE
        RESOURCE_LOCK "gpu"
        SKIP_REGULAR_EXPRESSION "GPU test skipped"
        ENVIRONMENT "CALIPER_DATA_DIR=${_cpp_test_scratch}/embed_app_data"
    )
    if(WIN32)
        add_custom_command(TARGET caliper_cpp_embed_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:caliper_cpp> $<TARGET_FILE_DIR:caliper_cpp_embed_tests>
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:caliper_embed> $<TARGET_FILE_DIR:caliper_cpp_embed_tests>
            COMMENT "Copying caliper_cpp.dll and caliper_embed.dll next to caliper_cpp_embed_tests")
        set_tests_properties(caliper_cpp_embed_abi_tests caliper_cpp_embed_tests PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:$<TARGET_FILE_DIR:caliper_cpp>;PATH=path_list_prepend:$<TARGET_FILE_DIR:caliper_embed>")
    endif()
    if(MSVC AND CALIPER_WITH_TORCH)
        add_custom_command(TARGET caliper_cpp_embed_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DSRC_DIR=${LIBTORCH_DIR}/lib"
                "-DDST_DIR=$<TARGET_FILE_DIR:caliper_cpp_embed_tests>"
                -P "${CMAKE_SOURCE_DIR}/cmake/copy_torch_dlls.cmake"
            COMMENT "Copying PyTorch DLLs to caliper_cpp_embed_tests directory")
    endif()
endif()
