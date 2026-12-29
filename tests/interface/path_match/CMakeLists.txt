# Library piece checks use saved original images and pick identities.
# All draws use the piece runtime on offscreen targets.
# A missing device returns 77.
caliper_match_suite(path REFERENCES BEHAVIOR
    SOURCES test_path_match.cpp
    LIBRARIES caliper_builder_session caliper_ui_vm)
