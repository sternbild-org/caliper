// Windows grants access through the workspace ACL rather than POSIX modes.
#include "core/session/tests/session_files.h"
void session_test::restrict_permissions(const std::string&) {}
