#include "core/platform/feed_provider.h"
#include "core/stores/feed_store.h"
#include "compute/device/device_adapter.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <powerbase.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

// The Windows telemetry provider (feed spec §6.2). Every signal here was probed
// ADMIN-FREE on this box before it was written (see the pass report); a signal
// that does not read is not registered — privilege-honest, never a faked value.
// CPU temperature and fan RPM need a kernel driver on Windows, so per the
// invariant those channels do not exist here.
namespace caliper_host {
namespace {

// Spec §2: 4096 samples ≈ 6+ minutes at 10 Hz. This ring capacity is the
// provider's (call-site) responsibility — made explicit here, once.
constexpr uint32_t kRingCapacity = 4096;
constexpr int      kPeriodMs     = 100;    // 10 Hz (spec §4)

// Host steady clock in ns. MSVC's steady_clock is QueryPerformanceCounter
// underneath — the same epoch across channels so instruments can align series.
int64_t now_ns() {
    return (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ---------------------------------------------------------------------------
// The single machine provider (one per process — one host, one sensor set).
// ---------------------------------------------------------------------------
struct Provider {
    FeedStore*        store = nullptr;
    std::thread       th;
    std::atomic<bool> stop{false};
    bool              running = false;   // lifecycle-thread only (no data race)

    // Which signals proved readable at start() → which channels exist.
    bool has_cpu = false, has_mem = false, has_power = false;
    bool has_gpu = false, has_gpu_temp = false, has_gpu_power = false;

    // CPU delta baseline (GetSystemTimes FILETIMEs as 100 ns ticks).
    uint64_t prev_idle = 0, prev_kernel = 0, prev_user = 0;

    std::unique_ptr<caliper::device::Sensors> sensors;

    // One-shot warn latches (a signal that fails mid-run logs ONCE).
    bool warned_cpu = false, warned_mem = false, warned_power = false;
    bool warned_gpu = false, warned_gpu_temp = false, warned_gpu_power = false;
};
Provider g_prov;

// --- samplers: each returns false on a read failure (skip the tick) ---

uint64_t ft_ticks(FILETIME f) {
    return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime;
}

bool read_cpu_times(uint64_t* idle, uint64_t* kernel, uint64_t* user) {
    FILETIME fi, fk, fu;
    if (!GetSystemTimes(&fi, &fk, &fu)) return false;
    *idle = ft_ticks(fi);
    *kernel = ft_ticks(fk);   // kernel time INCLUDES idle
    *user = ft_ticks(fu);
    return true;
}

// CPU utilization % from the delta since the previous tick.
bool sample_cpu(float* out) {
    uint64_t idle, kernel, user;
    if (!read_cpu_times(&idle, &kernel, &user)) return false;
    uint64_t di = idle - g_prov.prev_idle;
    uint64_t dt = (kernel - g_prov.prev_kernel) + (user - g_prov.prev_user);
    g_prov.prev_idle = idle;
    g_prov.prev_kernel = kernel;
    g_prov.prev_user = user;
    *out = dt ? (float)(100.0 * (double)(dt - di) / (double)dt) : 0.0f;
    return true;
}

// Used-memory % straight from the OS (dwMemoryLoad IS this — the T2-ratified
// name: it is used-memory, not pressure; the name never overclaims).
bool sample_mem(float* out) {
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return false;
    *out = (float)ms.dwMemoryLoad;
    return true;
}

// Net battery power W. SYSTEM_BATTERY_STATE.Rate is mW, signed-in-a-ULONG:
// negative = discharging — the SAME convention as the macOS channel
// (InstantAmperage-derived). ~0 W when charged on AC — honest, and it swings
// once running on battery (probed on this box: present, 0 on AC at 96%).
bool sample_power(float* out) {
    SYSTEM_BATTERY_STATE b;
    // NTSTATUS spelled as LONG (0 == STATUS_SUCCESS): winternl.h stays out of
    // this TU under WIN32_LEAN_AND_MEAN.
    LONG st = CallNtPowerInformation(SystemBatteryState, nullptr, 0,
                                     &b, sizeof(b));
    if (st != 0 || !b.BatteryPresent) return false;
    *out = (float)((LONG)b.Rate / 1000.0);
    return true;
}

void warn_once(bool* latch, const char* channel) {
    if (*latch) return;
    *latch = true;
    std::fprintf(stderr, "[feed] %s: sensor read failed; failing ticks are "
                         "skipped, never a faked value\n", channel);
}

// The 10 Hz sampling loop. Each available channel is sampled and pushed with a
// single shared timestamp per tick; a read failure skips only that channel
// (stale = visible via timestamps), never a faked value.
void sample_loop() {
    while (!g_prov.stop.load(std::memory_order_relaxed)) {
        const int64_t t = now_ns();
        float v;
        if (g_prov.has_cpu) {
            if (sample_cpu(&v)) g_prov.store->push("sys.cpu.util", t, v);
            else warn_once(&g_prov.warned_cpu, "sys.cpu.util");
        }
        if (g_prov.has_mem) {
            if (sample_mem(&v)) g_prov.store->push("sys.mem.used", t, v);
            else warn_once(&g_prov.warned_mem, "sys.mem.used");
        }
        if (g_prov.sensors) {
            // One sample gives the channels the same timestamp. A parked
            // device can miss a tick. Leave a gap for that counter only.
            const auto gpu = g_prov.sensors->sample();
            auto report = [&](bool enabled, const char* id, std::optional<float> value, bool* warned) {
                if (!enabled) return;
                if (value) g_prov.store->push(id, t, *value);
                else warn_once(warned, id);
            };
            report(g_prov.has_gpu, "sys.gpu.util", gpu.utilization_percent, &g_prov.warned_gpu);
            report(g_prov.has_gpu_temp, "sys.gpu.temp", gpu.temperature_c, &g_prov.warned_gpu_temp);
            report(g_prov.has_gpu_power, "sys.gpu.power", gpu.power_w, &g_prov.warned_gpu_power);
        }
        if (g_prov.has_power) {
            if (sample_power(&v)) g_prov.store->push("sys.power.battery", t, v);
            else warn_once(&g_prov.warned_power, "sys.power.battery");
        }
        // Sleep the period in short slices so stop() joins within ~20 ms.
        for (int i = 0; i < kPeriodMs / 20 &&
                        !g_prov.stop.load(std::memory_order_relaxed); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

}  // namespace

void feed_provider_start(FeedStore& store) {
    if (g_prov.running) return;   // already live (idempotent)
    g_prov.store = &store;
    g_prov.stop.store(false, std::memory_order_relaxed);

    // --- probe availability + prime baselines (all admin-free) ---
    // CPU: baseline the time counters so the first sample is a real delta.
    g_prov.has_cpu = read_cpu_times(&g_prov.prev_idle, &g_prov.prev_kernel,
                                    &g_prov.prev_user);
    {
        float tmp;
        g_prov.has_mem = sample_mem(&tmp);
        // Battery: absent on a desktop box — the channel honestly does not
        // exist there (BatteryPresent gates inside the sampler).
        g_prov.has_power = sample_power(&tmp);
    }

    // The store registers channels before the first reader. Only a
    // successful startup measurement proves that a counter is available.
    std::string error;
    auto* adapter = caliper::device::select(caliper::device::Export::Stream, error);
    if (adapter) g_prov.sensors = adapter->open_sensors(caliper::device::first_visible);
    g_prov.has_gpu = g_prov.has_gpu_temp = g_prov.has_gpu_power = false;
    if (g_prov.sensors) {
        // The Windows probe missed about 24 percent of reads while the
        // device was parked. Sample at the start, midpoint and end of one
        // feed period to allow wakeup without delaying a second tick.
        for (int elapsed = 0; elapsed <= kPeriodMs; elapsed += kPeriodMs / 2) {
            if (elapsed) std::this_thread::sleep_for(std::chrono::milliseconds(kPeriodMs / 2));
            const auto gpu = g_prov.sensors->sample();
            g_prov.has_gpu |= gpu.utilization_percent.has_value();
            g_prov.has_gpu_temp |= gpu.temperature_c.has_value();
            g_prov.has_gpu_power |= gpu.power_w.has_value();
            if (g_prov.has_gpu && g_prov.has_gpu_temp && g_prov.has_gpu_power) break;
        }
    }
    if (!g_prov.has_gpu && !g_prov.has_gpu_temp && !g_prov.has_gpu_power) g_prov.sensors.reset();

    // Register the readable channels (once; the store refuses duplicates, so a
    // re-start after a stop on the SAME persistent store is a no-op here). The
    // 4096-sample ring capacity is passed explicitly at every call site (§2).
    struct Reg { bool on; const char* id; const char* name; const char* units; };
    const Reg regs[] = {
        {g_prov.has_cpu,       "sys.cpu.util",     "CPU Utilization",  "%"},
        {g_prov.has_mem,       "sys.mem.used",     "Memory Used",      "%"},
        {g_prov.has_gpu,       "sys.gpu.util",     "GPU Utilization",  "%"},
        {g_prov.has_gpu_temp,  "sys.gpu.temp",     "GPU Temperature",  "degC"},
        {g_prov.has_gpu_power, "sys.gpu.power",    "GPU Power",        "W"},
        {g_prov.has_power,     "sys.power.battery","Battery Power",    "W"},
    };
    for (const auto& r : regs) {
        if (!r.on) continue;
        store.add_channel(r.id, r.name, r.units, 10.0f, kRingCapacity);
    }
    // Report the store's authoritative live count (add_channel refuses dups, so
    // a re-start on the persistent store adds nothing new — count unchanged).
    std::fprintf(stderr,
                 "[feed] Windows provider: %u channels live "
                 "(cpu=%d mem=%d gpu=%d gputemp=%d gpupower=%d power=%d) @ 10 Hz\n",
                 store.channel_count(), g_prov.has_cpu, g_prov.has_mem,
                 g_prov.has_gpu, g_prov.has_gpu_temp, g_prov.has_gpu_power,
                 g_prov.has_power);

    g_prov.running = true;
    g_prov.th = std::thread(sample_loop);
}

void feed_provider_stop() {
    if (!g_prov.running) return;
    g_prov.stop.store(true, std::memory_order_relaxed);
    if (g_prov.th.joinable()) g_prov.th.join();
    g_prov.running = false;

    // Release the device only after the sampler stops.
    g_prov.sensors.reset();
    // Re-arm the one-shot warn latches for the next run.
    g_prov.warned_cpu = g_prov.warned_mem = g_prov.warned_power = false;
    g_prov.warned_gpu = g_prov.warned_gpu_temp = g_prov.warned_gpu_power = false;
}

}  // namespace caliper_host
