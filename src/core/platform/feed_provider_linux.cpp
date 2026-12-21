// Host services own one sampler. Probe before the first reader, then keep
// all sensor access on the sampler thread until stop joins it.
#include "core/platform/feed_provider.h"
#include "core/platform/feed_provider_linux.h"
#include "core/stores/feed_store.h"
#include "compute/device/device_adapter.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <thread>

namespace caliper_host {
namespace procfs {
std::optional<Ticks> cpu(std::istream& input) {
    std::string label;
    uint64_t user, nice, system, idle, wait, irq, softirq, steal;
    // The kernel includes guest time in user and nice. Do not count it twice.
    if (!(input >> label >> user >> nice >> system >> idle >> wait >> irq >> softirq >> steal)
        || label != "cpu") return {};
    return Ticks{user + nice + system + irq + softirq + steal, idle + wait};
}

std::optional<float> utilization(Ticks before, Ticks after) {
    if (before.busy > after.busy || before.idle > after.idle) return {};
    const double busy = after.busy - before.busy;
    const double elapsed = busy + (after.idle - before.idle);
    if (!elapsed) return {};
    return 100 * busy / elapsed;
}

std::optional<float> memory(std::istream& input) {
    std::optional<uint64_t> total, available;
    std::string key, unit;
    while (input >> key) {
        if (key == "MemTotal:" || key == "MemAvailable:") {
            uint64_t kb;
            if (!(input >> kb >> unit) || unit != "kB") return {};
            (key == "MemTotal:" ? total : available) = kb;
            if (total && available) break;
        }
        input.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    }
    if (!total || !*total || !available || *available > *total) return {};
    return 100.0 * (*total - *available) / *total;
}
}  // namespace procfs

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Value = std::optional<float>;
// The feed.v1 ring holds 4096 samples at the specified nominal 10 Hz.
constexpr int frequency = 10;
constexpr auto period = std::chrono::nanoseconds(std::chrono::seconds(1)) / frequency;
constexpr uint32_t capacity = 4096;

Value fan_speed(const fs::path& input) {
    int speed;
    if (input.empty() || !(std::ifstream(input) >> speed) || speed < 0) return {};
    // A fault file is optional. If it exists, require a confirmed good sensor.
    const auto fault = input.string().substr(0, input.string().size() - std::string_view("input").size()) + "fault";
    std::error_code ec;
    int flag;
    if (fs::exists(fault, ec) && (!(std::ifstream(fault) >> flag) || flag)) return {};
    if (ec) return {};
    return speed;
}

fs::path find_fan() {
    std::vector<fs::path> paths;
    std::error_code ec;
    for (fs::directory_iterator chip("/sys/class/hwmon", ec), end; chip != end; chip.increment(ec)) {
        std::error_code error;
        for (fs::directory_iterator entry(chip->path(), error); entry != end; entry.increment(error)) {
            const auto name = entry->path().filename().string();
            if (name.starts_with("fan") && name.ends_with("_input")) paths.push_back(entry->path());
        }
    }
    // feed.v1 has a single fan channel. Keep its identity for this run.
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) if (fan_speed(path)) return path;
    return {};
}

std::optional<procfs::Ticks> ticks() {
    std::ifstream input("/proc/stat");
    return procfs::cpu(input);
}

struct Sampler {
    FeedStore& store;
    fs::path fan = find_fan();
    std::unique_ptr<caliper::device::Sensors> sensors;
    std::optional<procfs::Ticks> previous = ticks();

    explicit Sampler(FeedStore& feed) : store(feed) {
        std::string error;
        auto* adapter = caliper::device::select(caliper::device::Export::Stream, error);
        // As for the display, the framework's first visible ordinal is zero.
        if (adapter) sensors = adapter->open_sensors(0);
        if (previous) store.add_channel("sys.cpu.util", "CPU Utilization", "%", frequency, capacity);
        sample(true);
    }

    void sample(bool probe) {
        const auto stamp = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        auto report = [&](const char* id, const char* name, const char* unit, Value value) {
            if (!value) return;
            if (probe) store.add_channel(id, name, unit, frequency, capacity);
            store.push(id, stamp, *value);
        };
        std::ifstream memory("/proc/meminfo");
        report("sys.mem.used", "Memory Used", "%", procfs::memory(memory));
        report("sys.fan.rpm", "Fan Speed", "rpm", fan_speed(fan));
        if (sensors) {
            auto gpu = sensors->sample();
            report("sys.gpu.util", "GPU Utilization", "%", gpu.utilization_percent);
            report("sys.gpu.temp", "GPU Temperature", "degC", gpu.temperature_c);
            report("sys.gpu.power", "GPU Power", "W", gpu.power_w);
        }
        if (probe) return;
        auto now = ticks();
        if (now && previous) {
            if (auto value = procfs::utilization(*previous, *now)) store.push("sys.cpu.util", stamp, *value);
        }
        previous = now;
    }

    void operator()(std::stop_token stop) {
        std::condition_variable_any timer;
        std::mutex mutex;
        std::unique_lock lock(mutex);
        // The cadence schedules measurements. A stop request wakes the thread.
        while (!stop.stop_requested()) {
            timer.wait_for(lock, stop, period, [] { return false; });
            if (!stop.stop_requested()) sample(false);
        }
    }
};

std::jthread worker;
}  // namespace

void feed_provider_start(FeedStore& store) {
    if (!worker.joinable()) worker = std::jthread(Sampler(store));
}

void feed_provider_stop() {
    worker = std::jthread{};
}
}  // namespace caliper_host
