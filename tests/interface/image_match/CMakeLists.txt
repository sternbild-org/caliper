# The match of the library piece image@1 with the built-in image of the scene view
# (design/programmable-graphics.md, Library Pieces). caliper_image_match_tests runs the piece's
# derive half in the producer runtime over fixed tensors, draws its versions in the draw runtime,
# and compares the picture, the picks and the item map with the app's scene view after the same
# image as protocol 3.2 messages, all offscreen on one device. Without a device the test skips
# and the binary exits 77, which ctest reports as skipped. With the environment variable
# CALIPER_IMAGE_MATCH_CAPTURE_DIR set, each case writes its two pictures and their difference there
# as PNG files. tests/interface/depth_match and tests/interface/segmentation_match use the
# rig of this folder and the same scene view sources.
caliper_match_suite(image SCENE_VIEW BEHAVIOR
    SOURCES test_image_match.cpp LIBRARIES caliper_builder_session caliper_ui_vm)
