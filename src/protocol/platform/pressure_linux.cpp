// Each monitor owns its cgroup counters. A shared PSI reader serializes
// kernel events. If the kernel lacks triggers the reader still samples PSI.
#include "protocol/platform/pressure_linux.h"
#include "protocol/platform/pressure_poller.h"
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <sys/sysinfo.h>
#include <unistd.h>

namespace caliper_host {
namespace pressure_detail {
inline constexpr char kLinuxSystemPsiPath[] = "/proc/pressure/memory";

class LinuxPsiTriggers {
public:
    LinuxPsiTriggers() = default;
    ~LinuxPsiTriggers() { close_all(); }
    LinuxPsiTriggers(const LinuxPsiTriggers&) = delete;
    LinuxPsiTriggers& operator=(const LinuxPsiTriggers&) = delete;

    LinuxPsiEvents read_events() {
        LinuxPsiEvents events;
        {
            // Release the discovery descriptor before registering PSI triggers.
            std::ifstream membership("/proc/self/cgroup", std::ios::binary);
            events.source_changed = update_linux_cgroup_v2_directory(membership, dir_);
        }
        if (events.source_changed) close_all();
        events.cgroup_dir = dir_;
        // A failed registration leaves all descriptors closed.
        if (fds_.front().fd < 0) {
            // low-memory-monitor 2.1 uses the system-wide PSI file.
            // https://sources.debian.org/src/low-memory-monitor/2.1-1/src/memory-pressure-monitor.c/
            if (dir_.empty() || !open_all((dir_ + "/memory.pressure").c_str())) {
                open_all(kLinuxSystemPsiPath);
            }
        }
        if (::poll(fds_.data(), fds_.size(), 0) <= 0) return events;
        if (!decode_linux_psi_poll_events(fds_, events)) {
            close_all();
            open_all(kLinuxSystemPsiPath);
            events.source_changed = true;
            return events;
        }
        if (events.low || events.medium || events.critical) {
            struct sysinfo info{};
            if (::sysinfo(&info) == 0 && info.totalram != 0) {
                events.free_ram_ratio = static_cast<double>(info.freeram) / static_cast<double>(info.totalram);
            }
        }
        return events;
    }

private:
    bool open_all(const char* path) {
        const std::string window = std::to_string(kLinuxPsiTriggerWindow.count());
        // Low, medium, and critical thresholds from GLib 2.86.0.
        const std::array triggers{"some 70000 " + window, "some 100000 " + window, "full 100000 " + window};
        for (size_t i = 0; i < triggers.size(); ++i) {
            auto& fd = fds_[i].fd;
            do {
                fd = ::open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
            } while (fd < 0 && errno == EINTR);
            if (fd < 0 || !write_trigger(fd, triggers[i])) {
                close_all();
                return false;
            }
        }
        return true;
    }

    static bool write_trigger(int fd, const std::string& trigger) {
        const auto size = trigger.size() + 1;
        ssize_t written;
        do {
            written = ::write(fd, trigger.c_str(), size);
        } while (written < 0 && errno == EINTR);
        return written == static_cast<ssize_t>(size);
    }

    void close_all() {
        for (auto& fd : fds_) {
            if (fd.fd >= 0) ::close(fd.fd);
            fd.fd = -1;
        }
    }

    std::string dir_;
    std::array<pollfd, 3> fds_{{{-1, POLLPRI, 0}, {-1, POLLPRI, 0}, {-1, POLLPRI, 0}}};
};

inline LinuxPsiSource& linux_psi_source() {
    static LinuxPsiTriggers triggers;
    // The timed safeguard still reads system-wide PSI even with cgroup triggers.
    static LinuxPsiSource source(
        [] { return machine_budget_detail::read_small_file(kLinuxSystemPsiPath); },
        linux_monotonic_seconds, [] { return triggers.read_events(); });
    return source;
}
}  // namespace pressure_detail

MemoryPressureLevel pressure_detail::system_pressure() {
    return read_linux_memory_pressure(linux_psi_source());
}

struct MemoryPressureMonitor::Source {
    LinuxPressureTracker tracker;
    pressure_detail::LinuxPsiSource& psi;
    LinuxEventsReader events;
    pressure_detail::Poller poller;

    Source(pressure_detail::LinuxPsiSource& source, LinuxEventsReader reader)
        : psi(source), events(std::move(reader)) {}
};

MemoryPressureMonitor::MemoryPressureMonitor(pressure_detail::LinuxPsiSource& psi, LinuxEventsReader events)
    : source_(std::make_shared<Source>(psi, std::move(events))) {
    // Capture the initial counter baselines before the poller starts.
    sample();
}

MemoryPressureMonitor::MemoryPressureMonitor()
    : MemoryPressureMonitor(pressure_detail::linux_psi_source(), machine_budget_detail::read_small_file) {
    source_->poller.start([this] {
        if (state_->alive.load(std::memory_order_acquire)) sample();
    });
}

MemoryPressureLevel MemoryPressureMonitor::read_source() {
    const auto psi = source_->psi.sample();
    // A move between the reads must not mix events from two cgroups.
    const auto file = pressure_detail::linux_cgroup_memory_events_path(psi.cgroup_dir);
    return source_->tracker.update(psi, source_->events(file), file);
}

void MemoryPressureMonitor::stop_platform_source() { source_->poller.stop(); }
}  // namespace caliper_host
