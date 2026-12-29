# The match of the library piece segmentation@1 with the built-in segmentation image of the scene view
# (design/programmable-graphics.md, Library Pieces): caliper_segmentation_match_tests, made with the rig
# of tests/interface/image_match. Without a device the test skips and the binary exits 77, which
# ctest reports as skipped.
caliper_match_suite(segmentation SCENE_VIEW BEHAVIOR
    SOURCES test_segmentation_match.cpp LIBRARIES caliper_builder_session caliper_ui_vm)
