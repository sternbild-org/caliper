#include "audio_support.h"
#include "test_viewer_helper.h"

// The device test requires MPS. The network test still exercises CPU staging.
void check_device_audio_off(caliper::Session&) {}
void check_device_audio_on(caliper::Session&, caliper_test::TestViewer&) {}
