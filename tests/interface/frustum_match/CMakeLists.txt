# The match of the library piece frustum@1 with the built-in frustum of a camera entity in the scene
# view (design/programmable-graphics.md, Library Pieces): caliper_frustum_match_tests, made with the
# rig of tests/interface/image_match. Without a device the test skips and the binary exits 77, which
# ctest reports as skipped.
caliper_match_suite(frustum SCENE_VIEW BEHAVIOR
    SOURCES test_frustum_match.cpp LIBRARIES caliper_builder_session caliper_ui_vm)
