// Linux pressure input for the monitor and its descriptor tests. The caller
// owns the stream and descriptors. A failed read leaves the source intact.
#pragma once

#include "protocol/base/memory_pressure.h"
#include <array>
#include <poll.h>

namespace caliper_host::pressure_detail {
inline bool update_linux_cgroup_v2_directory(std::istream& input, std::string& directory) {
    std::string membership;
    // Read the complete proc text. A failed read cannot confirm a move.
    std::getline(input, membership, '\0');
    if (!input.eof() || input.bad()) return false;

    std::string next = machine_budget_detail::parse_cgroup_v2_path(membership);
    if (!next.empty()) {
        if (next.front() != '/') next.insert(next.begin(), '/');
        while (!next.empty() && next.back() == '/') next.pop_back();
        next.insert(0, "/sys/fs/cgroup");
    }
    if (next == directory) return false;
    directory = std::move(next);
    return true;
}

inline std::string linux_cgroup_memory_events_path(const std::string& dir) {
    return dir.empty() ? "/sys/fs/cgroup/memory.events" : dir + "/memory.events";
}
inline bool decode_linux_psi_poll_events(const std::array<pollfd, 3>& fds, LinuxPsiEvents& events) {
    for (const auto& fd : fds) {
        if (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
    }
    events.low = (fds[0].revents & POLLPRI) != 0;
    events.medium = (fds[1].revents & POLLPRI) != 0;
    events.critical = (fds[2].revents & POLLPRI) != 0;
    return true;
}

}  // namespace caliper_host::pressure_detail
