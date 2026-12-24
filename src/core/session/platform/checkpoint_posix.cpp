#include "core/session/checkpoint_files.h"
#include "core/session/util.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

namespace caliper_builder::session_detail {

namespace fs = std::filesystem;
int flush_checkpoint(int fd);
std::optional<std::string> file_mtime_utc(const std::string& path) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return std::nullopt;
    return utc_text(static_cast<std::int64_t>(st.st_mtime));
}

static void sync_checkpoint_entry(const fs::path& path, int flags) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | flags);
    if (fd < 0) throw std::system_error(errno, std::generic_category(), "Open checkpoint for sync");
    const int status = flush_checkpoint(fd);
    const int error = errno;
    ::close(fd);
    if (status < 0) throw std::system_error(error, std::generic_category(), "Sync workspace checkpoint");
}

void sync_checkpoint_directory(const fs::path& path) {
    sync_checkpoint_entry(path, O_DIRECTORY);
}

Error sync_checkpoint_file(const fs::path& temp, const std::string&) {
    sync_checkpoint_entry(temp, 0);
    return {};
}

void publish_checkpoint(const fs::path& temp, const fs::path& target, std::error_code& ec) {
    fs::rename(temp, target, ec);
}

}  // namespace caliper_builder::session_detail
