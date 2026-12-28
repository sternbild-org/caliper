// Options, scripts, child processes and waits that the cases of the inline chat settings share. No case touches the key
// store of the system, reaches a host off loopback or uses a real key.
#pragma once

#include "app/builder/agent_settings.h"
#include "support/settings_files.h"
#include "support/test_wait.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>

namespace settings_test {

inline caliper_host::AgentSettings::Options options_in(const std::string& dir, caliper_builder::agent::KeyStore* keys) {
    caliper_host::AgentSettings::Options o;
    o.settings_path = (fs::path(dir) / "widget-agent.json").string();
    o.cache_dir = dir;
    o.keys = keys;
    o.now = [] { return 2.0e9; };
    return o;
}

inline bool contains(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

inline bool alive(long pid) { return pid > 0 && (::kill((pid_t)pid, 0) == 0 || errno == EPERM); }

inline void write_executable_script(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
    }
    fs::permissions(path,
                    fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec |
                        fs::perms::group_read | fs::perms::group_exec |
                        fs::perms::others_read | fs::perms::others_exec,
                    fs::perm_options::replace);
}

// The child reports readiness after it arms the signal handler. A second
// FIFO holds the child in a read until the settings ask it to stop.
inline void install_child(const fs::path& program, const fs::path& pipe) {
    REQUIRE(::mkfifo(pipe.c_str(), 0600) == 0);
    REQUIRE(::mkfifo((pipe.string() + ".wait").c_str(), 0600) == 0);
    write_executable_script(program,
        "#!/bin/sh\n"
        "trap \"printf stopped > '" + pipe.string() + ".end'; exit 0\" TERM\n"
        "printf '%s\\n' \"$$\" > '" + pipe.string() + "'\n"
        "read line <> '" + pipe.string() + ".wait'\n");
}

// Waits until `ready()` is true, at most `limit`.
template <class F>
bool wait_until(F ready, std::chrono::seconds limit) {
    const auto deadline = std::chrono::steady_clock::now() + caliper_test::scaled_wait(limit);
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

}  // namespace settings_test
