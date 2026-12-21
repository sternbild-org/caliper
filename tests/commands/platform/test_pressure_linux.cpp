// Exercise kernel event decoding and per-monitor baselines. Each case owns
// its input and advances the injected clock without a background worker.
#include "protocol/platform/pressure_linux.h"
#include "support/scoped_env.h"
#include <doctest/doctest.h>
#include <map>

using namespace caliper_host;
using caliper_test::ScopedEnv;

TEST_CASE("memory_pressure: Linux PSI descriptor errors take precedence over events") {
    using pressure_detail::decode_linux_psi_poll_events;
    using pressure_detail::LinuxPsiEvents;
    std::array<pollfd, 3> fds{};
    fds[0].revents = POLLPRI;
    fds[1].revents = POLLIN;
    fds[2].revents = POLLPRI;
    LinuxPsiEvents events;
    CHECK(decode_linux_psi_poll_events(fds, events));
    CHECK(events.low);
    CHECK_FALSE(events.medium);
    CHECK(events.critical);

    for (const short error : {POLLERR, POLLHUP, POLLNVAL}) {
        fds[2].revents = static_cast<short>(POLLPRI | error);
        events = {};
        CHECK_FALSE(decode_linux_psi_poll_events(fds, events));
        CHECK_FALSE(events.low);
        CHECK_FALSE(events.critical);
    }
}

TEST_CASE("memory_pressure: each Linux monitor receives a PSI event after a delayed sample") {
    ScopedEnv clear_override("CALIPER_MEMORY_PRESSURE_OVERRIDE", nullptr);
    using pressure_detail::LinuxPsiEvents;
    using pressure_detail::read_linux_memory_pressure;
    double now = 0.0;
    std::string group = "first";
    LinuxPsiEvents pending;
    pressure_detail::LinuxPsiSource input(
        [] { return std::string{}; }, [&] { return now; }, [&] {
            auto events = pending;
            events.cgroup_dir = group;
            pending = {};
            return events;
        });
    auto events = [](const std::string&) { return std::string{}; };
    MemoryPressureMonitor first(input, events);
    MemoryPressureMonitor second(input, events);
    std::vector<MemoryPressureLevel> changes;
    first.subscribe([&](MemoryPressureLevel level) { changes.push_back(level); });

    pending = {true, false, false, 0.5};
    CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kWarning);
    now = 2.0;
    CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kNormal);
    CHECK(first.sample() == MemoryPressureLevel::kWarning);
    CHECK(first.sample() == MemoryPressureLevel::kNormal);
    CHECK(second.sample() == MemoryPressureLevel::kWarning);
    CHECK(second.sample() == MemoryPressureLevel::kNormal);
    pending = {false, false, true, 0.5};
    CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kCritical);
    now = 4.0;
    CHECK(first.sample() == MemoryPressureLevel::kCritical);
    CHECK(first.sample() == MemoryPressureLevel::kNormal);
    const std::vector<MemoryPressureLevel> expected = {
        MemoryPressureLevel::kWarning, MemoryPressureLevel::kNormal,
        MemoryPressureLevel::kCritical, MemoryPressureLevel::kNormal,
    };
    CHECK(changes == expected);

    SUBCASE("Retire active and unread events from the old cgroup") {
        pending = {true, false, false, 0.5};
        CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kWarning);
        group = "second";
        pending.source_changed = true;
        CHECK(first.sample() == MemoryPressureLevel::kNormal);
        CHECK(second.sample() == MemoryPressureLevel::kNormal);
    }

    SUBCASE("Deliver new cgroup events after the report window") {
        group = "second";
        pending = {false, false, true, 0.5, true};
        CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kCritical);
        now = 6.0;
        CHECK(read_linux_memory_pressure(input) == MemoryPressureLevel::kNormal);

        MemoryPressureMonitor late(input, events);
        CHECK(late.current_level() == MemoryPressureLevel::kNormal);
        CHECK(late.sample() == MemoryPressureLevel::kNormal);
        CHECK(first.sample() == MemoryPressureLevel::kCritical);
        CHECK(second.sample() == MemoryPressureLevel::kCritical);
        CHECK(first.sample() == MemoryPressureLevel::kNormal);
        CHECK(second.sample() == MemoryPressureLevel::kNormal);
    }
}

TEST_CASE("memory_pressure: one Linux sample uses the same cgroup for PSI and memory.events") {
    ScopedEnv clear_override("CALIPER_MEMORY_PRESSURE_OVERRIDE", nullptr);
    std::string group = "first", file;
    bool move = false;
    pressure_detail::LinuxPsiSource input(
        [] { return std::string{}; }, [] { return 0.0; }, [&] {
            pressure_detail::LinuxPsiEvents events;
            events.cgroup_dir = group;
            if (move) group = "second";
            return events;
        });
    MemoryPressureMonitor monitor(input, [&](const std::string& path) {
        file = path;
        return path == "first/memory.events" ? "max 1\n" : "max 2\n";
    });
    move = true;
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    CHECK(group == "second");
    CHECK(file == "first/memory.events");
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    CHECK(file == "second/memory.events");
}

TEST_CASE("memory_pressure: Linux cgroup discovery retains the last known source") {
    ScopedEnv clear_override("CALIPER_MEMORY_PRESSURE_OVERRIDE", nullptr);
    using pressure_detail::LinuxPsiEvents;
    std::optional<std::string> membership;
    std::string directory;
    LinuxPsiEvents pending;
    double now = 0.0;
    pressure_detail::LinuxPsiSource input(
        [] { return std::string{}; }, [&] { return now; }, [&] {
            std::istringstream discovery(membership.value_or(""));
            if (!membership) discovery.setstate(std::ios::failbit);
            auto events = pending;
            pending = {};
            events.source_changed = pressure_detail::update_linux_cgroup_v2_directory(discovery, directory);
            events.cgroup_dir = directory;
            return events;
        });
    std::string counters = "max 1\n";
    std::string file;
    MemoryPressureMonitor monitor(input, [&](const std::string& path) {
        file = path;
        return counters;
    });
    CHECK(file == "/sys/fs/cgroup/memory.events");

    membership = "0::/first\n";
    counters = "max 4\n";
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    CHECK(file == "/sys/fs/cgroup/first/memory.events");
    pending = {true, false, false, 0.5};
    CHECK(input.sample().level() == MemoryPressureLevel::kWarning);

    // The report window ends without a monitor sample. Both file reads fail.
    now = std::chrono::duration<double>(pressure_detail::kLinuxPsiTriggerWindow).count();
    membership.reset();
    counters.clear();
    CHECK(monitor.sample() == MemoryPressureLevel::kWarning);
    CHECK(file == "/sys/fs/cgroup/first/memory.events");

    membership = "0::/first\n";
    counters = "max 5\n";
    CHECK(monitor.sample() == MemoryPressureLevel::kCritical);
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);

    pending = {true, false, false, 0.5};
    CHECK(input.sample().level() == MemoryPressureLevel::kWarning);
    membership = "0::/second\n";
    counters = "max 40\n";
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    CHECK(file == "/sys/fs/cgroup/second/memory.events");
    counters = "max 41\n";
    CHECK(monitor.sample() == MemoryPressureLevel::kCritical);

    membership = "5:memory:/second\n";
    counters = "max 80\n";
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    CHECK(file == "/sys/fs/cgroup/memory.events");
}

TEST_CASE("memory_pressure: Linux monitor observes timed PSI and retains its cgroup events") {
    ScopedEnv clear_override("CALIPER_MEMORY_PRESSURE_OVERRIDE", nullptr);
    std::string psi = "some avg10=61.00\nfull avg10=60.01\n";
    std::string events = "max 4\n";
    double now = 0.0;
    pressure_detail::LinuxPsiSource input([&] { return psi; }, [&] { return now; });
    MemoryPressureMonitor monitor(input, [&](const std::string&) { return events; });
    std::vector<MemoryPressureLevel> changes;
    monitor.subscribe([&](MemoryPressureLevel level) { changes.push_back(level); });
    CHECK(monitor.current_level() == MemoryPressureLevel::kNormal);
    // The first update arrives late, but the original sample starts the timer.
    for (now = 2.0; now < 30.0; now += 0.5) {
        CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    }
    CHECK(pressure_detail::read_linux_memory_pressure(input) == MemoryPressureLevel::kCritical);
    CHECK(monitor.sample() == MemoryPressureLevel::kCritical);
    {
        ScopedEnv override("CALIPER_MEMORY_PRESSURE_OVERRIDE", "normal");
        CHECK(pressure_detail::read_linux_memory_pressure(input) == MemoryPressureLevel::kNormal);
        CHECK(monitor.current_level() == MemoryPressureLevel::kNormal);
    }
    psi.clear();
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    events = "max 5\n";
    CHECK(pressure_detail::read_linux_memory_pressure(input) == MemoryPressureLevel::kNormal);
    CHECK(monitor.sample() == MemoryPressureLevel::kCritical);
    CHECK(monitor.sample() == MemoryPressureLevel::kNormal);
    const std::vector<MemoryPressureLevel> expected = {
        MemoryPressureLevel::kCritical, MemoryPressureLevel::kNormal,
        MemoryPressureLevel::kCritical, MemoryPressureLevel::kNormal,
    };
    CHECK(changes == expected);
}
