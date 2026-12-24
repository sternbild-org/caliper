// Prepare test files with the same access and publication rules as the host.
// A fixture owns the temporary workspace and its session throughout the call.
#pragma once

#include "core/session/session.h"
#include <filesystem>
#include <memory>

namespace session_test {
void restrict_permissions(const std::string& path);
void interrupt_rename(std::unique_ptr<caliper_builder::Session>& session, const std::string& workspace,
                      const std::string& manifest, const std::string& blueprint);
}
