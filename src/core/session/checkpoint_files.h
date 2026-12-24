// The writer owns both paths until publication. Flush the closed temporary
// file before the callback and replace the target only after the callback.
// A failed sync can throw a system error. Replacement reports its error to
// the caller, which owns cleanup of the temporary file.
#pragma once

#include <core/error.h>
#include <filesystem>
#include <system_error>

namespace caliper_builder::session_detail {
Error sync_checkpoint_file(const std::filesystem::path& temp, const std::string& path);
void publish_checkpoint(const std::filesystem::path& temp, const std::filesystem::path& target,
                        std::error_code& ec);
}
