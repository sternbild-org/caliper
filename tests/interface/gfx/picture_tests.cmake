# The same offscreen device and the same saved images serve all picture suites.
function(caliper_picture_test suite)
    set(target caliper_${suite}_pictures)
    add_executable(${target} tests/support/gfx/gfx_main.cpp
        tests/interface/gfx/platform/pictures_linux.cpp ${ARGN})
    target_include_directories(${target} PRIVATE tests src third_party/stb)
    target_compile_definitions(${target} PRIVATE CALIPER_MATCH_SUITE="${suite}")
    target_link_libraries(${target} PRIVATE caliper_draw_host caliper_device caliper_test_support
        caliper_tensor_bridge caliper::sdk volk::volk)
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "gfx;spark;long" RESOURCE_LOCK gpu
        ENVIRONMENT "CALIPER_MATCH_REFERENCES=${PROJECT_SOURCE_DIR}/tests/support/match_references;VK_LAYER_VALIDATE_SYNC=1")
endfunction()

caliper_picture_test(scene_view tests/interface/gfx/picture_scene.cpp ${CALIPER_SCENE_VIEW_SOURCES})

caliper_picture_test(library tests/interface/gfx/picture_pieces.cpp)
target_compile_definitions(caliper_library_pictures PRIVATE
    CALIPER_PICTURE_INPUTS="${PROJECT_SOURCE_DIR}/tests/support/fixtures/pictures")
