# Library piece checks use saved original images and pick identities.
# All draws use the piece runtime on offscreen targets.
# A missing device returns 77.
caliper_match_suite(boxes REFERENCES BEHAVIOR
    SOURCES test_boxes_match.cpp)
