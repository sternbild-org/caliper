#include "core/platform/spawn_options.h"

#include "protocol/caliper_codes.gen.h"


namespace caliper_builder::acp {

std::string ExitStatus::describe() const {
    if (exited) return "exit code " + std::to_string(code);
    if (signal != 0) return "signal " + std::to_string(signal);
    return "unknown status";
}

namespace detail {

bool has_nul(const std::string& s) { return s.find('\0') != std::string::npos; }

std::string quote_arg(const std::string& a) {
    if (!a.empty() && a.find_first_of(" \t\n'\"\\$`") == std::string::npos) return a;
    std::string out = "'";
    for (char c : a) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

Error check_options(const SpawnOptions& options) {
    if (options.argv.empty() || options.argv[0].empty())
        return {caliper_codes::kProcessBadArgument, "The program to run is empty."};
    for (const auto& a : options.argv)
        if (has_nul(a)) return {caliper_codes::kProcessBadArgument, "An argument contains a NUL byte."};
    for (const auto& v : options.env) {
        if (v.name.empty() || v.name.find('=') != std::string::npos || has_nul(v.name))
            return {caliper_codes::kProcessBadArgument, "An environment variable has an invalid name.", v.name};
        if (has_nul(v.value))
            return {caliper_codes::kProcessBadArgument, "An environment variable's value contains a NUL byte.", v.name};
    }
    if (has_nul(options.cwd)) return {caliper_codes::kProcessBadArgument, "The working folder contains a NUL byte."};
    return {};
}

}  // namespace

std::string describe_spawn(const SpawnOptions& options) {
    std::string out;
    for (std::size_t i = 0; i < options.argv.size(); ++i) {
        if (i) out += ' ';
        out += detail::quote_arg(options.argv[i]);
    }
    if (!options.cwd.empty()) out += " (in " + detail::quote_arg(options.cwd) + ")";
    if (!options.env.empty()) {
        out += " env set:";
        for (const auto& v : options.env) out += " " + v.name;
    }
    if (!options.env_remove.empty()) {
        out += " env removed:";
        for (const auto& n : options.env_remove) out += " " + n;
    }
    if (!options.inherit_environment) out += " (clean environment)";
    return out;
}

}  // namespace caliper_builder::acp
