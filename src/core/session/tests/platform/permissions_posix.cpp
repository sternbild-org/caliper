#include "core/session/tests/session_files.h"
#include "core/session/tests/helpers.h"

namespace session_test {
void restrict_permissions(const std::string& path) {
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
}
}
