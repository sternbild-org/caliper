#include "core/session/checkpoint_files.h"
#include "core/session/util.h"
#include <sys/stat.h>
#include <windows.h>
#include <fcntl.h>
#include <io.h>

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

Error sync_checkpoint_file(const fs::path& temp, const std::string& path) {
    const int fd = _wopen(temp.c_str(), _O_WRONLY | _O_BINARY);
    if (fd < 0) return Error(caliper_codes::kSessionIo, "The checkpoint could not open for sync.", path);
    const int status = _commit(fd);
    _close(fd);
    if (status != 0) return Error(caliper_codes::kSessionIo, "The checkpoint could not sync.", path);
    return {};
}

void publish_checkpoint(const fs::path& temp, const fs::path& target, std::error_code& ec) {
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        ec.assign(static_cast<int>(GetLastError()), std::system_category());
}

}  // namespace caliper_builder::session_detail
