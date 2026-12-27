# The pixel comparison between the app and the browser module
# (design/programmable-graphics.md, Pixel Comparison).
#
# caliper_draw_parity_tests checks what needs no GPU. caliper_draw_parity_app writes the fixture
# (two instances of pieces as PROGRAM frames and one version of each resource as RESOURCE frames)
# into <build>/tests/draw_parity/out and draws it
# with the app's draw runtime on Metal, offscreen. web/test/draw_parity.spec.ts draws the same
# frames with the browser module in headless Chromium and compares the color and ID targets; it
# reads the folder that CALIPER_DRAW_PARITY_DIR names. Without a Metal device the tool writes the
# fixture only and exits 77, which ctest reports as skipped.
#
# The draw runtime (caliper_draw) is defined with the builder after this folder, thus the target
# is made by a call deferred to the end of the top folder.
function(caliper_draw_parity_targets)
    if(NOT TARGET caliper_draw OR NOT TARGET caliper_net)
        return()
    endif()
    set(_dir "${CMAKE_SOURCE_DIR}/tests/interface/draw_parity")
    # What needs no GPU: the fixture's frames and plan, the decode of PROGRAM with the pin's hash,
    # the params, the module's refusals, and an install of each program on the recording backend.
    # The host's colormaps come from the tensor bridge's tables (colormap_lut), compiled in as the
    # graphics suite compiles them.
    add_executable(caliper_draw_parity_tests "${_dir}/test_draw_parity.cpp")
    target_include_directories(caliper_draw_parity_tests PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(caliper_draw_parity_tests PRIVATE caliper_draw caliper_net caliper_tensor_bridge caliper::sdk caliper_test_support
        $<TARGET_NAME_IF_EXISTS:caliper_builder_blueprint>)
    set_target_properties(caliper_draw_parity_tests PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_draw_parity_tests COMMAND caliper_draw_parity_tests)
    set_tests_properties(caliper_draw_parity_tests PROPERTIES LABELS "gfx;draw_parity" TIMEOUT 0)
    if(NOT APPLE)
        return()
    endif()
    add_executable(caliper_draw_parity_app "${_dir}/draw_parity_app.mm")
    target_include_directories(caliper_draw_parity_app PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/stb")
    target_link_libraries(caliper_draw_parity_app PRIVATE caliper_draw caliper_net caliper_tensor_bridge caliper::sdk $<TARGET_NAME_IF_EXISTS:caliper_builder_blueprint>
        "-framework Metal" "-framework MetalPerformanceShaders" "-framework Foundation")
    set_source_files_properties("${_dir}/draw_parity_app.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(caliper_draw_parity_app PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_draw_parity_app
        COMMAND caliper_draw_parity_app "${CMAKE_BINARY_DIR}/tests/draw_parity/out")
    set_tests_properties(caliper_draw_parity_app PROPERTIES LABELS "gfx;draw_parity;long" SKIP_RETURN_CODE 77 TIMEOUT 0
        RESOURCE_LOCK "gpu;draw_parity_out")
    # The scene comparison (scene_parity.h): the scene fixtures drawn by the app's scene view with the
    # library pieces into <out>/scene, which draw_parity.spec.ts compares with the browser module's.
    # The scene view (src/runtime/live/live_scene.cpp, with the piece form reader scene_piece_form.cpp) is
    # compiled in with the draw layer, as the graphics suite compiles it.
    if(TARGET caliper_draw_host AND TARGET caliper_scene)
        add_executable(caliper_scene_parity_app "${_dir}/scene_parity_app.mm"
            "${CMAKE_SOURCE_DIR}/src/runtime/live/live_scene.cpp" "${CMAKE_SOURCE_DIR}/src/runtime/live/scene_legacy.cpp" "${CMAKE_SOURCE_DIR}/src/runtime/live/scene_piece_form.cpp")
        target_include_directories(caliper_scene_parity_app PRIVATE
            "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/stb" "${CMAKE_SOURCE_DIR}/tests")
        target_link_libraries(caliper_scene_parity_app PRIVATE caliper_draw_host caliper_scene caliper_gfx caliper_net
            caliper_tensor_bridge caliper::sdk "-framework Metal" "-framework Foundation")
        set_source_files_properties("${_dir}/scene_parity_app.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        set_target_properties(caliper_scene_parity_app PROPERTIES
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
        add_test(NAME caliper_scene_parity_app
            COMMAND caliper_scene_parity_app "${CMAKE_BINARY_DIR}/tests/draw_parity/out")
        set_tests_properties(caliper_scene_parity_app PROPERTIES LABELS "gfx;draw_parity;long" SKIP_RETURN_CODE 77 TIMEOUT 0
            RESOURCE_LOCK "gpu;draw_parity_out")
    endif()
    # The whole dashboard: the recorded MNIST run in tests/interface/draw_parity/dashboard,
    # drawn by the app's blueprint runtime offscreen on Metal into <build>/tests/draw_parity/dashboard_out,
    # which web/test/session_page_parity.spec.ts compares with the browser's blueprint page
    # (CALIPER_DASHBOARD_PARITY_DIR). Without a Metal device it exits 77, a skip.
    if(TARGET caliper_blueprint_runtime)
        add_executable(caliper_dashboard_parity_app "${_dir}/dashboard_parity_app.cpp")
        target_include_directories(caliper_dashboard_parity_app PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_link_libraries(caliper_dashboard_parity_app PRIVATE caliper_blueprint_runtime)
        set_target_properties(caliper_dashboard_parity_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        caliper_blueprint_runtime_fonts(caliper_dashboard_parity_app)
        add_test(NAME caliper_draw_parity_dashboard_app
            COMMAND caliper_dashboard_parity_app "${_dir}/dashboard" "${_dir}/pieces"
                    "${CMAKE_BINARY_DIR}/tests/draw_parity/dashboard_out")
        set_tests_properties(caliper_draw_parity_dashboard_app PROPERTIES
            LABELS "gfx;draw_parity;long" SKIP_RETURN_CODE 77 TIMEOUT 0 RESOURCE_LOCK gpu)

        # UI piece parity (tests/interface/ui_parity/ui_parity_app.cpp): renders a healthy UI piece
        # before/after interaction and a mid-plot faulting piece offscreen on Metal into
        # <build>/tests/ui_parity/out for web/test/session_ui_parity.spec.ts.
        add_executable(caliper_ui_parity_app "${CMAKE_SOURCE_DIR}/tests/interface/ui_parity/ui_parity_app.cpp")
        target_include_directories(caliper_ui_parity_app PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_link_libraries(caliper_ui_parity_app PRIVATE caliper_blueprint_runtime)
        set_target_properties(caliper_ui_parity_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        caliper_blueprint_runtime_fonts(caliper_ui_parity_app)
        add_test(NAME caliper_ui_parity_app
            COMMAND caliper_ui_parity_app "${CMAKE_BINARY_DIR}/tests/ui_parity/out")
        set_tests_properties(caliper_ui_parity_app PROPERTIES
            LABELS "gfx;draw_parity;ui_parity;long" SKIP_RETURN_CODE 77 TIMEOUT 0 RESOURCE_LOCK gpu)
    endif()

    # The Spark gate runs both Vulkan exporters. Compare their snapshots only after
    # both finish, even when CTest runs the gate in parallel.
    if(TARGET caliper_vulkan_backend AND TEST caliper_ui_parity_app)
        add_test(NAME caliper_instrument_page_parity
            COMMAND npm run test:browser -w web -- --project=swiftshader --grep @long
                --reporter=list,./check-results.mjs
                --output "${CMAKE_BINARY_DIR}/tests/page_parity/results"
                test/session_page_parity.spec.ts test/session_ui_parity.spec.ts
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        set_tests_properties(caliper_instrument_page_parity PROPERTIES
            LABELS "gfx;draw_parity;long;spark" TIMEOUT 0
            DEPENDS "caliper_draw_parity_dashboard_app;caliper_ui_parity_app")
        # A missing capture or WebAssembly module must fail the device gate.
        set_property(TEST caliper_instrument_page_parity PROPERTY ENVIRONMENT
            "CALIPER_REQUIRE_PARITY_APP=1"
            "CALIPER_DASHBOARD_PARITY_DIR=${CMAKE_BINARY_DIR}/tests/draw_parity/dashboard_out"
            "CALIPER_UI_PARITY_DIR=${CMAKE_BINARY_DIR}/tests/ui_parity/out"
            "CALIPER_SHOTS=${CMAKE_BINARY_DIR}/tests/page_parity/shots")
    endif()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL caliper_draw_parity_targets)
