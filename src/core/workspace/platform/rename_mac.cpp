#include "core/workspace/platform/handles_posix.h"
#include <stdio.h>

namespace caliper_workspace::files {

int rename_exclusive(int source, const char* from, int target, const char* to) {
    // A stage must never replace a folder that another writer just installed.
    return ::renameatx_np(source, from, target, to, RENAME_EXCL);
}

}
