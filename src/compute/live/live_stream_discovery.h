// live_stream_discovery.h: lists the caliper.serve() streams of this host.
//
// A call holds the identity of the host and one open record at a time, and nothing stays after
// it. The call also removes the records of dead producers. The caller owns the list.
// Any thread can call it.
#pragma once

#include "compute/live/discovery.h"   // SessionEntry

#include <string>
#include <vector>

namespace caliper_live {

// StreamFile in _net.py publishes private JSON records in <root>/streams/.
// Only local records with a loopback URL at the specified port qualify.
// Linux checks the lock on a version 2 record. macOS checks the PID and
// start time in a version 1 record. Leave unverifiable records in place.
bool list_streams(const std::string& root, std::vector<SessionEntry>* out, std::string* err);
inline std::string streams_dir(const std::string& root) { return root + "/streams"; }

}  // namespace caliper_live
