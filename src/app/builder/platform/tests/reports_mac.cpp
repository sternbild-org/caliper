#include "app/builder/platform/tests/reports.h"
#include <cstdlib>
#include <filesystem>

// The crash reports of the caliper executable in the system's folder for
// them, on macOS; empty elsewhere.
std::set<std::string> crash_reports() {
    std::set<std::string> out;
    const char* home = std::getenv("HOME");
    if (!home) return out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(std::string(home) + "/Library/Logs/DiagnosticReports", ec)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("caliper-", 0) == 0) out.insert(name);
    }
    return out;
}
