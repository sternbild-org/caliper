// Process identity and OS conventions for environment variables.
#pragma once

#include "protocol/base/process_info.h"  // IWYU pragma: export

namespace caliper::platform {
char path_list_separator();
const char* home_variable();
// Pass null to remove the variable. Change the environment before threads
// start. The C runtime returns zero for success.
int set_environment(const char* key, const char* value);
}
