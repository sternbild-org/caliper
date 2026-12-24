// The process owns its ID. Each call reads it again because fork changes it.
// Concurrent callers get the same ID in one process.
#pragma once

namespace caliper::platform {
char path_list_separator();
const char* home_variable();
int process_id();
// Pass null to remove the variable. Change the environment before threads
// start. The C runtime returns zero for success.
int set_environment(const char* key, const char* value);
}
