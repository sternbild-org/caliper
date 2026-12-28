// The calls of a local socket that differ between the hosts.
#pragma once

#include <cstdint>

#include <sys/types.h>

namespace caliper_live {

extern const int kNoSignal;       // for sendmsg(): a viewer that has gone raises no signal
extern const int kReceiveFlags;   // for recvmsg()
// True where a viewer that accept() could not take keeps waiting, thus poll() reports it again.
extern const bool kWaitingViewerStays;

bool prepare_socket(int fd);
// The user and the process of the other end. The process is 0 when this one cannot see it.
bool socket_peer(int fd, uid_t* user, int32_t* pid);

}  // namespace caliper_live
