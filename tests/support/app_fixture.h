// Temporary workspaces, file data and command invocations for AppSession tests.
#pragma once

#include "core/commands/command.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

namespace caliper_test {

// A folder of this run's own (support/test_temp.h), removed when the case ends.
struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& name);
    ~TempDir();
    std::string str(const std::string& sub) const { return (path / sub).string(); }
};

std::string read_text(const std::string& path);
void write_text(const std::string& path, const std::string& text);
std::string b64(const std::string& in);
std::string unb64(const std::string& in);
caliper_builder::CommandInvocation inv(
    const std::string& name, nlohmann::json args = nlohmann::json::object(),
    caliper_builder::CommandOrigin origin = caliper_builder::CommandOrigin::ui);

}  // namespace caliper_test
