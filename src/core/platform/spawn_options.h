// Argument checks are independent of the launch API. The caller owns the
// options and receives an error for the first invalid field.
#pragma once
#include "core/platform/subprocess.h"

namespace caliper_builder::acp::detail {
bool has_nul(const std::string& s);
std::string quote_arg(const std::string& a);
Error check_options(const SpawnOptions& options);
}
