// live_run_reclamation.h: removes the files that a dead producer left in the session folder.
//
// Each call holds its own claim, the lock of the session folder, until it returns. No other
// state exists. The lock of the token file is the proof that the producer has gone.
// Any thread can call these functions, and no call waits for the folder lock.
#pragma once

#include <string>

namespace caliper_live {

struct SessionPaths;   // live_shm.h

// Remove the token, the socket and the record of a session without an owner.
void clean_session(const SessionPaths& paths);

// Remove a token file that its producer did not rename to its final name.
void clean_new_token(const std::string& path);

}  // namespace caliper_live
