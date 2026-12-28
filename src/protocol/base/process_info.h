// App paths and load records read the environment and ID of the caller.
#pragma once

namespace caliper::platform {

// Read the borrowed environment before any thread changes it.
char** environment();

// Read the ID on each call because fork changes it.
int process_id();

}  // namespace caliper::platform
