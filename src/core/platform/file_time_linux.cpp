#include "core/platform/file_time.h"
#include <sys/stat.h>

namespace caliper::platform {

timespec modified_time(const struct stat& info) { return info.st_mtim; }
timespec changed_time(const struct stat& info) { return info.st_ctim; }

}
