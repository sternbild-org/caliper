#include "core/session/util.h"
#include <sys/stat.h>
#include <fcntl.h>

namespace caliper_builder::session_detail {

namespace fs = std::filesystem;
std::optional<std::string> file_mtime_utc(const std::string& path) {
    struct _stat64 st;
    if (_wstat64(fs::u8path(path).wstring().c_str(), &st) != 0) return std::nullopt;
    return utc_text(static_cast<std::int64_t>(st.st_mtime));
}

void sync_checkpoint_directory(const fs::path& path) {
    // MOVEFILE_WRITE_THROUGH commits the replacement with the directory entry.
    (void)path;
}

}  // namespace caliper_builder::session_detail
