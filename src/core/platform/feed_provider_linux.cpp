// The host starts and stops one Linux sampler. It borrows the store until
// stop joins the thread. An unavailable counter reports zero without a sample.
#include "core/platform/feed_provider.h"
#include "core/platform/feed_hwmon_linux.h"
#include "core/platform/feed_nvml_linux.h"
#include "core/platform/system_feed.h"
#include "protocol/base/machine_budget.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace caliper_host {
namespace {

// registry/limits.toml, telemetry_feed_ring and telemetry_feed_period_ms.
// These match the Mac feed and retain more than six minutes at 10 Hz.
constexpr uint32_t kRingCapacity = 4096;
constexpr int kPeriodMs = 100;

// The aggregate cpu line of /proc/stat includes guest ticks in user and nice.
enum CpuField { User, Nice, System, Idle, IoWait, Irq, SoftIrq, Steal, FieldCount };
using CpuTicks = std::array<uint64_t, FieldCount>;

std::optional<CpuTicks> read_cpu() {
    std::ifstream stat("/proc/stat");
    std::string line;
    if (!std::getline(stat, line)) return std::nullopt;
    std::istringstream fields(line);
    std::string field;
    if (!(fields >> field) || field != "cpu") return std::nullopt;
    CpuTicks ticks;
    for (auto& tick : ticks) {
        if (!(fields >> field)) return std::nullopt;
        // Procfs uses the same unsigned decimal format for ticks and memory.
        const auto value = parse_linux_memory_value(field);
        if (!value) return std::nullopt;
        tick = *value;
    }
    return ticks;
}

std::optional<float> utilization(const CpuTicks& before, const CpuTicks& after) {
    double busy = 0, total = 0;
    for (size_t i = 0; i < after.size(); ++i) {
        // Counters can go backwards, in particular iowait. Discard this interval.
        if (after[i] < before[i]) return std::nullopt;
        const auto delta = after[i] - before[i];
        total += delta;
        // Idle CPUs, I/O waits and time taken by the hypervisor do no local work.
        if (i != Idle && i != IoWait && i != Steal) busy += delta;
    }
    if (total == 0) return std::nullopt;
    return static_cast<float>(100 * busy / total);
}

std::optional<float> read_memory() {
    // MemAvailable includes reclaimable pages. Use the host totals from one
    // report because the process memory budget can have a separate cgroup cap.
    std::ifstream info("/proc/meminfo");
    std::optional<uint64_t> total, available;
    std::string line;
    while (std::getline(info, line)) {
        std::istringstream fields(line);
        std::string key, value, unit;
        if (!(fields >> key) || (key != "MemTotal:" && key != "MemAvailable:")) continue;
        if (!(fields >> value >> unit) || unit != "kB") return std::nullopt;
        const auto amount = parse_linux_memory_value(value);
        if (!amount) return std::nullopt;
        if (key == "MemTotal:") total = amount;
        else available = amount;
        if (total && available) break;
    }
    if (!total || !*total || !available || *available > *total) return std::nullopt;
    return static_cast<float>(100.0 * (*total - *available) / *total);
}

struct Provider {
    std::promise<void> stop;
    std::thread sampler;
    FeedReadResult on_read;

    void shutdown() {
        if (sampler.joinable()) {
            stop.set_value();
            sampler.join();
        }
        on_read = {};
    }

    ~Provider() { shutdown(); }
};

Provider& provider() {
    // Construct after the host store so the sampler also stops first at exit.
    static Provider instance;
    return instance;
}

void sample(FeedStore& store, std::optional<CpuTicks> cpu, bool memory,
            const std::filesystem::path& fan, const GpuFeeds& gpu,
            std::future<void> stop, const FeedReadResult& on_read) try {
    using namespace std::chrono;
    // The first CPU percentage needs a full interval after the baseline.
    while (stop.wait_for(milliseconds(kPeriodMs)) == std::future_status::timeout) {
        const auto time = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        auto report = [&](const char* id, std::optional<float> value) {
            const uint64_t seq = value ? store.push(id, time, *value) : 0;
            if (on_read) on_read(id, seq);
        };
        if (cpu) {
            std::optional<float> value;
            if (auto ticks = read_cpu()) {
                value = utilization(*cpu, *ticks);
                cpu = ticks;
            }
            report(system_feed::cpu.id, value);
        }
        if (memory) report(system_feed::memory.id, read_memory());
        if (!fan.empty()) report(system_feed::fan.id, hwmon::fan_speed(fan));
        if (gpu.utilization) report(system_feed::gpu.id, gpu.utilization());
        if (gpu.temperature) report(system_feed::gpu_temperature.id, gpu.temperature());
        if (gpu.power) report(system_feed::gpu_power.id, gpu.power());
    }
} catch (const std::exception& error) {
    std::fprintf(stderr, "[feed] Linux sampler stopped: %s\n", error.what());
}
} // namespace

void feed_provider_start(FeedStore& store, FeedReadResult on_read) try {
    auto& current = provider();
    if (current.sampler.joinable()) return;

    auto cpu = read_cpu();
    const bool memory = read_memory().has_value();
    auto fan = hwmon::find_fan("/sys/class/hwmon");
    auto gpu = open_gpu_feeds();
    if (!cpu && !memory && fan.empty() && !gpu.utilization && !gpu.temperature && !gpu.power) return;
    system_feed::register_channels(store, kRingCapacity, kPeriodMs, {
        {system_feed::cpu, cpu.has_value()},
        {system_feed::memory, memory},
        {system_feed::fan, !fan.empty()},
        {system_feed::gpu, bool(gpu.utilization)},
        {system_feed::gpu_temperature, bool(gpu.temperature)},
        {system_feed::gpu_power, bool(gpu.power)},
    });
    current.stop = std::promise<void>{};
    current.on_read = std::move(on_read);
    current.sampler = std::thread(sample, std::ref(store), cpu, memory, std::move(fan),
                                  std::move(gpu), current.stop.get_future(), std::cref(current.on_read));
} catch (const std::exception& error) {
    std::fprintf(stderr, "[feed] Linux sampler could not start: %s\n", error.what());
}

void feed_provider_stop() {
    provider().shutdown();
}
} // namespace caliper_host
