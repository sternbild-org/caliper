# Library piece checks use saved original images and pick identities.
# All draws use the piece runtime on offscreen targets.
# A missing device returns 77.
caliper_match_suite(points REFERENCES
    SOURCES test_points_match.cpp test_points_cues.cpp)
