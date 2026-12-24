#pragma once
#include "app/shell/desktop_settings.h"
#include "core/workspace/platform/handles_posix.h"
#include "settings_times.h"

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_host {
namespace fs = std::filesystem;
namespace settings {
inline bool publish(const fs::path& file, const fs::path& path) {
    // Do not replace settings that another writer published between checks.
    return caliper_workspace::files::rename_exclusive(AT_FDCWD, file.c_str(), AT_FDCWD, path.c_str()) == 0;
}
}

struct DesktopSettings::File {
    std::error_code error;
    int fd;
    explicit File(const fs::path& path)
        : fd(::open(path.c_str(), O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)) {
        if (fd < 0) error = {errno, std::generic_category()};
    }
    ~File() { if (fd >= 0) ::close(fd); }

    static Revision revision(const struct stat& info) {
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
            return {std::make_error_code(std::errc::invalid_argument)};
        const auto [modified, changed] = settings::times(info);
        return {{}, {uint64_t(info.st_dev), uint64_t(info.st_ino), uint64_t(info.st_size),
                     uint64_t(modified.tv_sec), uint64_t(modified.tv_nsec),
                     uint64_t(changed.tv_sec), uint64_t(changed.tv_nsec)}};
    }

    Revision revision() const {
        if (error) return {error};
        struct stat info{};
        if (::fstat(fd, &info) != 0) return {{errno, std::generic_category()}};
        return revision(info);
    }

    std::ptrdiff_t read(std::string& buffer) const { return ::read(fd, buffer.data(), buffer.size()); }

    bool write(const std::string& text, std::size_t previous_size) const {
        return ::pwrite(fd, text.data(), text.size(), 0) == static_cast<std::ptrdiff_t>(text.size()) &&
               (text.size() >= previous_size || ::ftruncate(fd, static_cast<off_t>(text.size())) == 0);
    }
};

DesktopSettings::Revision DesktopSettings::inspect(const fs::path& path) {
    // Use identity and change time as well as size and modification time.
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) return {{errno, std::generic_category()}};
    return File::revision(info);
}
}  // namespace caliper_host
