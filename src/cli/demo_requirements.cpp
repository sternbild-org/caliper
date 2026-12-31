// Demo requirements check the host version and collect the licenses for an installation.
#include "cli/demo_requirements.h"

#include "cli/cli_demo.h"
#include "cli/demo_install.h"
#include "cli/platform/tools.h"
#include "runtime/instrument_host/host_version.h"

#include <cctype>
#include <set>

namespace caliper_host {

namespace {

std::string lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool parse_semver_prefix(const std::string& s, int& maj, int& min, int& pat) {
    size_t i = 0;
    auto read_uint = [&](int& out_val) -> bool {
        if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
        long long v = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            v = v * 10 + (s[i] - '0');
            if (v > 100000000) return false;
            ++i;
        }
        out_val = static_cast<int>(v);
        return true;
    };
    if (!read_uint(maj)) return false;
    if (i >= s.size() || s[i] != '.') return false;
    ++i;
    if (!read_uint(min)) return false;
    if (i >= s.size() || s[i] != '.') return false;
    ++i;
    if (!read_uint(pat)) return false;
    return true;
}

}  // namespace

std::string join_demo_strings(const std::vector<std::string>& items, const char* sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

bool check_caliper_min(const DemoSpec& demo, const std::string& host_version, std::string* error) {
    if (demo.caliper_min.empty()) return true;
    int req_maj = 0, req_min = 0, req_pat = 0;
    if (!parse_semver_prefix(demo.caliper_min, req_maj, req_min, req_pat)) {
        // Commit pins (for example "d1665162") are not compared as semver.
        return true;
    }
    const std::string actual_ver = host_version.empty() ? std::string(kHostVersionStr) : host_version;
    int host_maj = 0, host_min = 0, host_pat = 0;
    if (!parse_semver_prefix(actual_ver, host_maj, host_min, host_pat)) {
        return true;
    }
    const bool too_old = (host_maj < req_maj) ||
                         (host_maj == req_maj && host_min < req_min) ||
                         (host_maj == req_maj && host_min == req_min && host_pat < req_pat);
    if (too_old) {
        if (error) {
            *error = "demo '" + demo.id + "' requires host compatibility version " + demo.caliper_min +
                     " or newer (this Caliper App has " + actual_ver + ")";
        }
        return false;
    }
    return true;
}

std::vector<std::string> compute_combined_licenses(const DemoSpec& spec) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& lic) {
        const std::string trimmed = trim_output(lic);
        if (!trimmed.empty() && seen.insert(trimmed).second) {
            out.push_back(trimmed);
        }
    };
    add(spec.license);
    for (const DemoDownloadSpec& d : spec.downloads) {
        add(d.license);
    }
    return out;
}

bool check_or_prompt_licenses(const DemoSpec& demo,
                              const std::vector<std::string>& required_licenses,
                              const DemoInstallOptions& opts,
                              std::ostream& out,
                              std::ostream& err) {
    if (required_licenses.empty() || opts.accept_license) return true;
    const std::string lic_str = join_demo_strings(required_licenses, ", ");
    if (!opts.input_is_tty || !opts.input) {
        err << kDemoErrorPrefix << "demo '" << demo.id << "' requires license acceptance (" << lic_str
            << "); re-run interactively or pass --accept-license\n";
        return false;
    }
    std::ostream& prompt_out = opts.json_output ? err : out;
    prompt_out << "Accept license (" << lic_str << ") for " << demo.title << "? [y/N]: ";
    prompt_out.flush();
    std::string line;
    if (!std::getline(*opts.input, line)) {
        err << kDemoErrorPrefix << "license not accepted for demo '" << demo.id << "'\n";
        return false;
    }
    const std::string ans = lower_copy(trim_output(line));
    if (ans != "y" && ans != "yes") {
        err << kDemoErrorPrefix << "license not accepted for demo '" << demo.id << "'\n";
        return false;
    }
    return true;
}


}  // namespace caliper_host
