#pragma once
// memory_pressure.h: cross-platform OS memory-pressure monitor and pure
// cross-platform parsers for Linux PSI / cgroup v2 and Windows low-memory
// notifications.
//
// Pressure levels:
//   - kNormal:   no system memory pressure.
//   - kWarning:  OS reports elevated memory pressure; consumers shrink
//                caches (step history rings, idle hub snapshots, Metal
//                precompiled shader cache).
//   - kCritical: OS reports critical memory pressure; consumers shrink caches,
//                stop heavy background jobs / managed runs, and refuse new
//                heavy work until pressure returns below critical.
//
// Platform sources (zero magic percentages invented by Caliper):
//   - macOS:   kern.memorystatus_vm_pressure_level (synchronous) and
//              DISPATCH_SOURCE_TYPE_MEMORYPRESSURE (event-driven via
//              libdispatch function-pointer handlers, compatible with plain
//              C++17 and Objective-C++ ARC without -fblocks).
//   - Linux:   PSI triggers and a sustained system-wide `full` PSI check,
//              plus cgroup v2 `memory.events` (`high`, `max`, `oom`, `oom_kill`).
//   - Windows: CreateMemoryResourceNotification(LowMemoryResourceNotification)
//              and QueryMemoryResourceNotification (first signaled check ->
//              kWarning; consecutive sustained signal -> kCritical; cleared ->
//              kNormal).
//   - Emscripten / other: kNormal unless overridden.
//
// Override: CALIPER_MEMORY_PRESSURE_OVERRIDE ("normal", "warning", "critical",
// case-insensitive) overrides current_level() and current_memory_pressure_level()
// for deterministic testing and diagnosis.
#include "protocol/env_gen.h"
#include "protocol/base/machine_budget.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace caliper_host {

enum class MemoryPressureLevel : int {
    kNormal = 0,
    kWarning = 1,
    kCritical = 2,
};

inline const char* memory_pressure_name(MemoryPressureLevel level) {
    switch (level) {
        case MemoryPressureLevel::kNormal: return "normal";
        case MemoryPressureLevel::kWarning: return "warning";
        case MemoryPressureLevel::kCritical: return "critical";
    }
    return "normal";
}

// Parses "normal", "warning", or "critical" (case-insensitive, optional
// surrounding ASCII whitespace). Returns false for any other text.
inline bool parse_memory_pressure_level(const char* text, MemoryPressureLevel* out) {
    if (!text) return false;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') ++text;
    char buf[16] = {};
    size_t n = 0;
    while ((*text >= 'a' && *text <= 'z') || (*text >= 'A' && *text <= 'Z')) {
        if (n + 1 >= sizeof(buf)) return false;
        buf[n++] = static_cast<char>(std::tolower(static_cast<unsigned char>(*text)));
        ++text;
    }
    buf[n] = '\0';
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') ++text;
    if (*text != '\0' || n == 0) return false;

    if (std::strcmp(buf, "normal") == 0) {
        if (out) *out = MemoryPressureLevel::kNormal;
        return true;
    }
    if (std::strcmp(buf, "warning") == 0) {
        if (out) *out = MemoryPressureLevel::kWarning;
        return true;
    }
    if (std::strcmp(buf, "critical") == 0) {
        if (out) *out = MemoryPressureLevel::kCritical;
        return true;
    }
    return false;
}

// Reads CALIPER_MEMORY_PRESSURE_OVERRIDE when set and valid.
inline bool memory_pressure_override(MemoryPressureLevel* out) {
    const char* v = std::getenv(caliper_env::kMemoryPressureOverride);
    if (!v || !*v) return false;
    return parse_memory_pressure_level(v, out);
}

// ---- Linux PSI & cgroup v2 pure parsers (compiled on every platform) ------------------

struct LinuxPsiSample {
    std::optional<double> some_avg10;
    std::optional<double> full_avg10;
    std::optional<uint64_t> some_total;
    std::optional<uint64_t> full_total;   // cumulative stall time in microseconds
};

struct LinuxCgroupMemoryEvents {
    std::optional<uint64_t> high;
    std::optional<uint64_t> max;
    std::optional<uint64_t> oom;
    std::optional<uint64_t> oom_kill;
};

namespace pressure_detail {

inline bool parse_u64_sv(std::string_view sv, uint64_t* out) {
    if (sv.empty()) return false;
    uint64_t value = 0;
    for (char ch : sv) {
        if (ch < '0' || ch > '9') return false;
        const uint64_t d = static_cast<uint64_t>(ch - '0');
        if (value > (std::numeric_limits<uint64_t>::max() - d) / 10ull) return false;
        value = value * 10ull + d;
    }
    if (out) *out = value;
    return true;
}

inline bool parse_psi_percent(std::string_view text, double* out) {
    if (text.empty() || text.size() >= 64 || text.front() == '.' || text.back() == '.') return false;
    double value = 0.0;
    double fraction = 0.0;
    for (char ch : text) {
        if (ch == '.' && fraction == 0.0) {
            fraction = 1.0;
            continue;
        }
        if (ch < '0' || ch > '9') return false;
        const int digit = ch - '0';
        if (fraction == 0.0) {
            value = 10.0 * value + digit;
        } else {
            fraction /= 10.0;
            value += fraction * digit;
        }
        if (value > 100.0) return false;
    }
    *out = value;
    return true;
}

inline std::string_view trim_sv(std::string_view sv) {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

}  // namespace pressure_detail

// Parses `/proc/pressure/memory` into `LinuxPsiSample`.
inline LinuxPsiSample parse_linux_psi_sample(std::string_view psi_text) {
    LinuxPsiSample s;
    size_t pos = 0;
    while (pos < psi_text.size()) {
        size_t nl = psi_text.find('\n', pos);
        if (nl == std::string_view::npos) nl = psi_text.size();
        std::string_view line = pressure_detail::trim_sv(psi_text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty()) continue;

        const size_t sp = line.find_first_of(" \t");
        if (sp == std::string_view::npos) continue;
        const std::string_view kind = line.substr(0, sp);
        const bool is_some = (kind == "some");
        const bool is_full = (kind == "full");
        if (!is_some && !is_full) continue;

        std::string_view rest = line.substr(sp + 1);
        while (!rest.empty()) {
            while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
            if (rest.empty()) break;
            size_t tok_end = rest.find_first_of(" \t");
            if (tok_end == std::string_view::npos) tok_end = rest.size();
            const std::string_view tok = rest.substr(0, tok_end);
            rest.remove_prefix(tok_end);

            const size_t eq = tok.find('=');
            if (eq == std::string_view::npos) continue;
            const std::string_view key = tok.substr(0, eq);
            const std::string_view val = tok.substr(eq + 1);
            if (key == "avg10") {
                double d = 0.0;
                auto& avg10 = is_some ? s.some_avg10 : s.full_avg10;
                avg10 = pressure_detail::parse_psi_percent(val, &d) ? std::optional{d} : std::nullopt;
            } else if (key == "total") {
                uint64_t u = 0;
                auto& total = is_some ? s.some_total : s.full_total;
                total = pressure_detail::parse_u64_sv(val, &u) ? std::optional{u} : std::nullopt;
            }
        }
    }
    return s;
}

// Parses Linux cgroup v2 `memory.events` text (`high <N>`, `max <N>`, `oom <N>`, `oom_kill <N>`).
inline LinuxCgroupMemoryEvents parse_linux_cgroup_memory_events(std::string_view events_text) {
    LinuxCgroupMemoryEvents ev;
    size_t pos = 0;
    while (pos < events_text.size()) {
        size_t nl = events_text.find('\n', pos);
        if (nl == std::string_view::npos) nl = events_text.size();
        std::string_view line = pressure_detail::trim_sv(events_text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty()) continue;

        const size_t sp = line.find_first_of(" \t");
        if (sp == std::string_view::npos) continue;
        const std::string_view key = line.substr(0, sp);
        const std::string_view val = pressure_detail::trim_sv(line.substr(sp + 1));
        uint64_t count = 0;
        if (!pressure_detail::parse_u64_sv(val, &count)) continue;

        if (key == "high") ev.high = count;
        else if (key == "max") ev.max = count;
        else if (key == "oom") ev.oom = count;
        else if (key == "oom_kill") ev.oom_kill = count;
    }
    return ev;
}

namespace pressure_detail {

// systemd-oomd v255 uses PSI full avg10 > 60% for at least 30 monotonic seconds.
// https://www.freedesktop.org/software/systemd/man/255/oomd.conf.html
// https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L66-L100
// https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L549
// https://github.com/systemd/systemd/blob/v255/src/oom/oomd-util.c#L579
// Keep the start time across delayed observations above the limit.
inline constexpr double kLinuxPsiLimit = 60.0;
inline constexpr double kLinuxPsiDuration = 30.0;
// The kernel computes `avg10` as a moving average with a period of 10
// seconds. Two readings that are further apart than this period do not show
// the pressure between them.
inline constexpr double kLinuxPsiAverageWindow = 10.0;

// GLib 2.86.0 uses a 2 s trigger window. The kernel limits reports to one per window.
// https://raw.githubusercontent.com/GNOME/glib/2.86.0/gio/gmemorymonitorpsi.c
// https://docs.kernel.org/accounting/psi.html
inline constexpr auto kLinuxPsiTriggerWindow = std::chrono::microseconds(2'000'000);

inline double linux_monotonic_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct LinuxPsiObservation {
    LinuxPsiSample sample;
    bool critical = false;  // Sustained system-wide full PSI.
    MemoryPressureLevel trigger_level = MemoryPressureLevel::kNormal;
    uint64_t warnings = 0;
    uint64_t critical_events = 0;
    uint64_t source_generation = 0;
    std::string cgroup_dir = {};

    MemoryPressureLevel level() const {
        return critical ? MemoryPressureLevel::kCritical : trigger_level;
    }
};

struct LinuxPsiEvents {
    bool low = false;
    bool medium = false;
    bool critical = false;
    std::optional<double> free_ram_ratio = std::nullopt;
    bool source_changed = false;
    std::string cgroup_dir = {};
};

// Direct reads and the monitor share the trigger window and the sustained PSI
// interval. Each monitor has its own cgroup event counter baselines.
class LinuxPsiSource {
public:
    using Reader = std::function<std::string()>;
    using Clock = std::function<double()>;
    // Each call returns the events pending at that sample.
    using EventReader = std::function<LinuxPsiEvents()>;

    explicit LinuxPsiSource(Reader reader, Clock clock = linux_monotonic_seconds,
                            EventReader events = {})
        : reader_(std::move(reader)), clock_(std::move(clock)), events_(std::move(events)) {}

    LinuxPsiObservation sample() {
        std::lock_guard<std::mutex> lock(mu_);
        LinuxPsiObservation observed{parse_linux_psi_sample(reader_())};
        const double now = clock_();
        observed.trigger_level = sample_triggers(now, observed.cgroup_dir);
        observed.warnings = warnings_;
        observed.critical_events = critical_events_;
        observed.source_generation = source_generation_;
        if (!std::isfinite(now) || now < 0.0 || (last_ && now < *last_) ||
            observed.sample.full_avg10.value_or(0.0) <= kLinuxPsiLimit) {
            since_.reset();
            last_.reset();
            return observed;
        }
        // Two readings more than one window apart leave an interval that no
        // reading saw. A caller without a monitor can read this seldom. The
        // kernel's cumulative stall time gives the mean pressure of that
        // interval. The timer continues only if that mean is above the limit.
        const std::optional<uint64_t> total = observed.sample.full_total;
        if (since_ && now - *last_ > kLinuxPsiAverageWindow) {
            const bool sustained =
                total && last_total_ && *total >= *last_total_ &&
                static_cast<double>(*total - *last_total_) / 1e6 > (now - *last_) * kLinuxPsiLimit / 100.0;
            if (!sustained) since_.reset();
        }
        if (!since_) since_ = now;
        last_ = now;
        last_total_ = total;
        observed.critical = now - *since_ >= kLinuxPsiDuration;
        return observed;
    }

private:
    MemoryPressureLevel sample_triggers(double now, std::string& cgroup_dir) {
        if (!events_) return MemoryPressureLevel::kNormal;
        if (!std::isfinite(now) || now < 0.0 || (last_trigger_sample_ && now < *last_trigger_sample_)) {
            last_trigger_sample_.reset();
            warning_until_.reset();
            critical_until_.reset();
            return MemoryPressureLevel::kNormal;
        }
        last_trigger_sample_ = now;

        LinuxPsiEvents events = events_();
        cgroup_dir = std::move(events.cgroup_dir);
        if (events.source_changed) {
            warning_until_.reset();
            critical_until_.reset();
            warnings_ = 0;
            critical_events_ = 0;
            ++source_generation_;
        }
        // GLib checks the ratio from sysinfo at the time of each PSI event.
        // https://raw.githubusercontent.com/GNOME/glib/2.86.0/gio/gmemorymonitorbase.c
        if (events.free_ram_ratio && *events.free_ram_ratio >= 0.0 && *events.free_ram_ratio <= 0.5) {
            const double until = now + std::chrono::duration<double>(kLinuxPsiTriggerWindow).count();
            // A direct read consumes POLLPRI. Each monitor also needs to see
            // that event if its next sample comes after the report window.
            if (events.low || events.medium) {
                ++warnings_;
                warning_until_ = until;
            }
            if (events.critical) {
                ++critical_events_;
                critical_until_ = until;
            }
        }
        if (critical_until_ && now < *critical_until_) return MemoryPressureLevel::kCritical;
        if (warning_until_ && now < *warning_until_) return MemoryPressureLevel::kWarning;
        return MemoryPressureLevel::kNormal;
    }

    Reader reader_;
    Clock clock_;
    EventReader events_;
    std::mutex mu_;
    uint64_t warnings_ = 0;
    uint64_t critical_events_ = 0;
    uint64_t source_generation_ = 0;
    std::optional<double> last_trigger_sample_;
    std::optional<double> warning_until_;
    std::optional<double> critical_until_;
    std::optional<double> since_;
    std::optional<double> last_;
    std::optional<uint64_t> last_total_;
};

inline MemoryPressureLevel read_linux_memory_pressure(LinuxPsiSource& source) {
    MemoryPressureLevel override;
    if (memory_pressure_override(&override)) return override;
    return source.sample().level();
}


}  // namespace pressure_detail

// Each monitor keeps its own cgroup event counter baselines.
class LinuxPressureTracker {
public:
    MemoryPressureLevel update(const pressure_detail::LinuxPsiObservation& psi,
                               std::string_view events_text = {}, std::string_view events_source = {}) {
        if (events_source != events_source_) {
            events_source_ = events_source;
            prev_events_ = {};
        }
        if (prev_source_generation_ && *prev_source_generation_ != psi.source_generation) {
            // An existing monitor can receive events from the new source.
            prev_warnings_ = 0;
            prev_critical_events_ = 0;
        }
        prev_source_generation_ = psi.source_generation;
        const auto ev = parse_linux_cgroup_memory_events(events_text);
        const bool max_grew = advance(ev.max, prev_events_.max);
        const bool oom_grew = advance(ev.oom, prev_events_.oom);
        const bool kill_grew = advance(ev.oom_kill, prev_events_.oom_kill);
        const bool high_grew = advance(ev.high, prev_events_.high);
        const bool warning = advance(psi.warnings, prev_warnings_);
        const bool critical = advance(psi.critical_events, prev_critical_events_);
        const auto level = psi.level();
        if (level == MemoryPressureLevel::kCritical || critical || max_grew || oom_grew || kill_grew) {
            return MemoryPressureLevel::kCritical;
        }
        if (high_grew || warning) return MemoryPressureLevel::kWarning;
        return level;
    }

private:
    static bool advance(std::optional<uint64_t> count, std::optional<uint64_t>& previous) {
        if (!count) return false;
        const bool grew = previous && *count > *previous;
        previous = count;
        return grew;
    }

    std::optional<uint64_t> prev_warnings_;
    std::optional<uint64_t> prev_critical_events_;
    std::optional<uint64_t> prev_source_generation_;
    LinuxCgroupMemoryEvents prev_events_;
    std::string events_source_;
};

// Stateful Windows pressure tracker driven directly by the OS kernel's
// LowMemoryResourceNotification signal (zero invented percentages):
//   - unsignaled (false)             -> kNormal
//   - first signaled (true)          -> kWarning
//   - sustained consecutive (true)   -> kCritical
class WindowsPressureTracker {
public:
    MemoryPressureLevel update(bool low_signaled) {
        if (!low_signaled) {
            consecutive_low_ = 0;
            return MemoryPressureLevel::kNormal;
        }
        if (consecutive_low_ < 2) ++consecutive_low_;
        return consecutive_low_ >= 2 ? MemoryPressureLevel::kCritical
                                     : MemoryPressureLevel::kWarning;
    }

    void reset() { consecutive_low_ = 0; }

private:
    int consecutive_low_ = 0;
};

namespace pressure_detail {
MemoryPressureLevel system_pressure();
}

// Synchronous OS memory-pressure probe (honoring CALIPER_MEMORY_PRESSURE_OVERRIDE).
inline MemoryPressureLevel current_memory_pressure_level() {
    MemoryPressureLevel ov = MemoryPressureLevel::kNormal;
    if (memory_pressure_override(&ov)) return ov;
    return pressure_detail::system_pressure();
}

// Event-driven / background-polled OS memory-pressure monitor.
class MemoryPressureMonitor {
public:
    using Callback = std::function<void(MemoryPressureLevel)>;

    MemoryPressureMonitor();
    // A monitor with an injected PSI reader samples only on request.
    using LinuxEventsReader = std::function<std::string(const std::string&)>;
    MemoryPressureMonitor(pressure_detail::LinuxPsiSource& psi, LinuxEventsReader events);

    ~MemoryPressureMonitor() {
        state_->alive.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(state_->mu);
            state_->callbacks.clear();
        }
        stop_platform_source();
    }

    MemoryPressureMonitor(const MemoryPressureMonitor&) = delete;
    MemoryPressureMonitor& operator=(const MemoryPressureMonitor&) = delete;

    uint64_t subscribe(Callback cb) {
        if (!cb) return 0;
        std::lock_guard<std::mutex> lk(state_->mu);
        const uint64_t id = state_->next_id++;
        state_->callbacks.emplace_back(id, std::move(cb));
        return id;
    }

    void unsubscribe(uint64_t id) {
        if (id == 0) return;
        std::lock_guard<std::mutex> lk(state_->mu);
        auto& cbs = state_->callbacks;
        for (auto it = cbs.begin(); it != cbs.end(); ++it) {
            if (it->first == id) {
                cbs.erase(it);
                break;
            }
        }
    }

    MemoryPressureLevel current_level() const {
        MemoryPressureLevel ov = MemoryPressureLevel::kNormal;
        if (memory_pressure_override(&ov)) return ov;
        return static_cast<MemoryPressureLevel>(state_->level.load(std::memory_order_acquire));
    }

    // Reads OS memory pressure now and notifies subscribers if the level changed.
    MemoryPressureLevel sample() {
        MemoryPressureLevel lvl = MemoryPressureLevel::kNormal;
        int prev;
        {
            // Keep each counter update and its published level in the same order.
            std::lock_guard<std::mutex> lock(sample_mu_);
            lvl = read_source();
            prev = state_->level.exchange(static_cast<int>(lvl), std::memory_order_acq_rel);
        }
        if (prev != static_cast<int>(lvl)) state_->invoke_callbacks(lvl);
        return current_level();
    }

    // Stops background pressure events before it sets the level and notifies
    // subscribers synchronously.
    void notify_for_test(MemoryPressureLevel level) {
        stop_platform_source();
        state_->level.store(static_cast<int>(level), std::memory_order_release);
        state_->invoke_callbacks(level);
    }

private:
    MemoryPressureLevel read_source();
    void stop_platform_source();

    struct SharedState {
        std::atomic<int> level{static_cast<int>(MemoryPressureLevel::kNormal)};
        std::atomic<bool> alive{true};
        std::mutex mu;
        uint64_t next_id = 1;
        std::vector<std::pair<uint64_t, Callback>> callbacks;

        void invoke_callbacks(MemoryPressureLevel lvl) {
            std::vector<Callback> copy;
            {
                std::lock_guard<std::mutex> lk(mu);
                copy.reserve(callbacks.size());
                for (const auto& entry : callbacks) copy.push_back(entry.second);
            }
            for (const Callback& cb : copy) {
                if (cb) cb(lvl);
            }
        }
    };

    struct Source;
    std::mutex sample_mu_;
    std::shared_ptr<SharedState> state_ = std::make_shared<SharedState>();
    std::shared_ptr<Source> source_;
};

}  // namespace caliper_host
