#include "core/workspace/platform/handles_posix.h"
#include <stdio.h>
#include <cerrno>

namespace caliper_workspace::files {

bool exclusive_rename_unsupported(int error) {
    // renamex_np(2) reserves ENOTSUP for a flag the volume does not support.
    return error == ENOTSUP;
}

int rename_exclusive(int source, const char* from, int target, const char* to) {
    // A stage must never replace a folder that another writer just installed.
    return ::renameatx_np(source, from, target, to, RENAME_EXCL);
}

}
