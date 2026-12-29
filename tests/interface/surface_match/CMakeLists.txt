# Library piece checks use saved original images and pick identities.
# All draws use the piece runtime on offscreen targets.
# A missing device returns 77.
caliper_match_suite(surface REFERENCES BEHAVIOR
    SOURCES test_surface_match.cpp
    LIBRARIES caliper_blueprint_runtime caliper_builder_operators)
