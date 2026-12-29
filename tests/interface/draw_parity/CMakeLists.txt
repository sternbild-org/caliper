# The pixel comparison between the app and the browser module
# (design/programmable-graphics.md, Pixel Comparison).
#
# caliper_draw_parity_tests checks what needs no GPU. caliper_draw_parity_app writes the fixture
# (two instances of pieces as PROGRAM frames and one version of each resource as RESOURCE frames)
# into <build>/tests/draw_parity/out and draws it
# with the app's draw runtime on the picture device, offscreen. web/test/draw_parity.spec.ts draws the same
# frames with the browser module in headless Chromium and compares the color and ID targets; it
# reads the folder that CALIPER_DRAW_PARITY_DIR names. Without a device the tool writes the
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
    # The tools of the app's side need the device of the pictures (tests/support/gfx/picture_device.h). Each CTest
    # entry that draws on Vulkan belongs to the device lane of Linux.
    if(NOT TARGET caliper_picture_device)
        return()
    endif()
    set(_lane long)
    if(NOT APPLE)
        list(APPEND _lane spark)
    endif()
    add_executable(caliper_draw_parity_app "${_dir}/draw_parity_app.cpp")
    target_include_directories(caliper_draw_parity_app PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/stb")
    target_link_libraries(caliper_draw_parity_app PRIVATE caliper_draw caliper_net caliper_tensor_bridge caliper::sdk
        caliper_picture_device $<TARGET_NAME_IF_EXISTS:caliper_builder_blueprint>)
    set_target_properties(caliper_draw_parity_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    add_test(NAME caliper_draw_parity_app
        COMMAND caliper_draw_parity_app "${CMAKE_BINARY_DIR}/tests/draw_parity/out")
    set_tests_properties(caliper_draw_parity_app PROPERTIES LABELS "gfx;draw_parity;${_lane}" SKIP_RETURN_CODE 77 TIMEOUT 0
        RESOURCE_LOCK "gpu;draw_parity_out")
    # The scene comparison (scene_parity.h): the scene fixtures drawn by the app's scene view with the
    # library pieces into <out>/scene, which draw_parity.spec.ts compares with the browser module's.
    # The scene view (src/runtime/live/live_scene.cpp, with the piece form reader scene_piece_form.cpp) is
    # compiled in with the draw layer, as the graphics suite compiles it.
    if(TARGET caliper_draw_host AND TARGET caliper_scene)
        add_executable(caliper_scene_parity_app "${_dir}/scene_parity_app.cpp" ${CALIPER_SCENE_VIEW_SOURCES})
        target_include_directories(caliper_scene_parity_app PRIVATE
            "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/stb" "${CMAKE_SOURCE_DIR}/tests")
        target_link_libraries(caliper_scene_parity_app PRIVATE caliper_draw_host caliper_scene caliper_gfx caliper_net
            caliper_tensor_bridge caliper::sdk caliper_picture_device)
        set_target_properties(caliper_scene_parity_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        add_test(NAME caliper_scene_parity_app
            COMMAND caliper_scene_parity_app "${CMAKE_BINARY_DIR}/tests/draw_parity/out")
        set_tests_properties(caliper_scene_parity_app PROPERTIES LABELS "gfx;draw_parity;${_lane}" SKIP_RETURN_CODE 77 TIMEOUT 0
            RESOURCE_LOCK "gpu;draw_parity_out")
    endif()
    # The whole dashboard: the recorded MNIST run in tests/interface/draw_parity/dashboard,
    # drawn by the app's blueprint runtime offscreen into <build>/tests/draw_parity/dashboard_out,
    # which web/test/session_page_parity.spec.ts compares with the browser's blueprint page
    # (CALIPER_DASHBOARD_PARITY_DIR). Without a device it exits 77, a skip.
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
            LABELS "gfx;draw_parity;${_lane}" SKIP_RETURN_CODE 77 TIMEOUT 0 RESOURCE_LOCK gpu)

        # UI piece parity (tests/interface/ui_parity/ui_parity_app.cpp): renders a healthy UI piece
        # before/after interaction and a mid-plot faulting piece offscreen into
        # <build>/tests/ui_parity/out for web/test/session_ui_parity.spec.ts.
        add_executable(caliper_ui_parity_app "${CMAKE_SOURCE_DIR}/tests/interface/ui_parity/ui_parity_app.cpp")
        target_include_directories(caliper_ui_parity_app PRIVATE "${CMAKE_SOURCE_DIR}/src")
        target_link_libraries(caliper_ui_parity_app PRIVATE caliper_blueprint_runtime)
        set_target_properties(caliper_ui_parity_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
        caliper_blueprint_runtime_fonts(caliper_ui_parity_app)
        add_test(NAME caliper_ui_parity_app
            COMMAND caliper_ui_parity_app "${CMAKE_BINARY_DIR}/tests/ui_parity/out")
        set_tests_properties(caliper_ui_parity_app PROPERTIES
            LABELS "gfx;draw_parity;ui_parity;${_lane}" SKIP_RETURN_CODE 77 TIMEOUT 0 RESOURCE_LOCK gpu)
    endif()
    # The browser's side of the comparisons. The hosted Mac has a Metal device and runs it in the workflow
    # (build.yml, macos-long). No hosted Linux runner has an NVIDIA GPU, thus the device lane runs it there, after
    # each tool that writes a side of the app. It needs `npm ci`, the bundles of `npm run build`, the headless shell
    # of Playwright and the WebAssembly views of the checkout. An absent one fails the entry.
    if(NOT APPLE AND TEST caliper_scene_parity_app AND TEST caliper_ui_parity_app)
        set(_out "${CMAKE_BINARY_DIR}/tests")
        set_property(TEST caliper_draw_parity_app caliper_scene_parity_app caliper_draw_parity_dashboard_app
            caliper_ui_parity_app APPEND PROPERTY FIXTURES_SETUP browser_parity)
        add_test(NAME caliper_browser_parity WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            COMMAND npm run test:browser -w web -- --project=swiftshader --grep @long
                --reporter=list,./check-results.mjs --output "${_out}/browser_parity/results"
                test/draw_parity.spec.ts test/interp_pieces.spec.ts test/session_page_parity.spec.ts test/session_ui_parity.spec.ts)
        set_tests_properties(caliper_browser_parity PROPERTIES
            LABELS "gfx;draw_parity;${_lane}" TIMEOUT 0 FIXTURES_REQUIRED browser_parity)
        set_property(TEST caliper_browser_parity PROPERTY ENVIRONMENT
            CALIPER_REQUIRE_PARITY_APP=1
            "CALIPER_DRAW_PARITY_DIR=${_out}/draw_parity/out"
            "CALIPER_DASHBOARD_PARITY_DIR=${_out}/draw_parity/dashboard_out"
            "CALIPER_UI_PARITY_DIR=${_out}/ui_parity/out"
            "CALIPER_INTERP_PIECES_OUT=${_out}/interp_pieces/out"
            "CALIPER_SHOTS=${_out}/browser_parity/shots"
            "CALIPER_PYTHON=${CALIPER_ACCEPTANCE_PYTHON}")
    endif()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL caliper_draw_parity_targets)
