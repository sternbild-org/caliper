#include "protocol/platform/whole_file_posix.h"
#include <stdio.h>

namespace caliper {

int rename_exclusive(int source, const char* from, int target, const char* to) {
    // A stage must never replace a folder that another writer just installed.
    return ::renameatx_np(source, from, target, to, RENAME_EXCL);
}

}
