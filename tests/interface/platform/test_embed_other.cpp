#include "../embed_fixture.h"

// A host without Metal keeps the CPU view alive for the shutdown check.
void check_device_shutdown(CaliperCore*&, CaliperViewDesc&, CaliperTensor&) {}
