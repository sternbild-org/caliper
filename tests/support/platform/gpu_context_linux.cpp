// Capture the memory state once when the driver refuses a context.
#include "gpu_context.h"
#include "test_proc_posix.h"

#include <fstream>

std::string caliper_test::gpu_context_details(std::string_view reason) {
    // Other renderer errors and the absence of a device do not identify a context refusal.
    if (reason.find("cuDevicePrimaryCtxRetain") == std::string_view::npos &&
        reason.find("Vulkan could not create the matched compute device.") == std::string_view::npos)
        return {};

    std::ifstream memory("/proc/meminfo");
    std::string report;
    for (std::string line; std::getline(memory, line);) {
        const auto field = line.substr(0, line.find(':'));
        if (field == "MemAvailable" || field == "MemFree" || field == "Cached")
            report += "\n" + line;
    }
    if (report.empty()) report = "\n/proc/meminfo unavailable";

    // A PID and its memory use identify a holder without a program name or command line.
    report += "\nnvidia-smi (PID, used memory in MiB):";
    Proc query;
    if (!query.start("/usr/bin/env", {"nvidia-smi", "--query-compute-apps=pid,used_memory",
                                     "--format=csv,noheader,nounits"}, {}) ||
        query.wait() != 0)
        return report + " unavailable";
    return report + (query.text.empty() ? " no compute processes" : "\n" + query.text);
}
