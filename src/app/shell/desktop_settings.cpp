#include "app/shell/desktop_settings.h"

#include "core/workspace/workspace_files.h"
#include "protocol/platform/whole_file.h"
#include "protocol/net/json.h"

#include <cerrno>
#include <cmath>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace caliper_host {
namespace fs = std::filesystem;
using caliper_net::Json;

namespace {
constexpr char kSettings[] = "settings.json";
constexpr char kLegacy[] = "desktop-zoom.json";
constexpr char kMigrated[] = ".desktop-zoom-migrated";
constexpr char kSize[] = "interface_size";
constexpr char kWriteError[] = "Check write access for settings.json.";
constexpr std::size_t kMaxBytes = 64 << 10;

// Check the numeric tokens of an already validated JSON document. The shared
// parser can round a large integer, overflow to infinity, or underflow to zero.
bool numbers_round_trip(std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"') {
            while (text[++i] != '"') {
                if (text[i] == '\\') ++i;
            }
        } else if (text[i] == '-' || (text[i] >= '0' && text[i] <= '9')) {
            const auto end = text.find_first_not_of("0123456789.eE+-", i);
            const auto token = text.substr(i, end - i);
            Json value;
            if (!Json::parse(token.data(), token.size(), &value, nullptr)) return false;
            if (!value.is_int()) {
                if (value.is_integer_token() || !std::isfinite(value.as_double())) return false;
                const auto mantissa = token.substr(0, token.find_first_of("eE"));
                if (value.as_double() == 0 && mantissa.find_first_of("123456789") != mantissa.npos)
                    return false;
            }
            i += token.size() - 1;
        }
    }
    return true;
}

}  // namespace

struct DesktopSettings::File {
    std::error_code error;
#ifdef _WIN32
    HANDLE handle;
    explicit File(const fs::path& path)
        : handle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {
        if (handle == INVALID_HANDLE_VALUE) error = {static_cast<int>(GetLastError()), std::system_category()};
    }
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

    Revision revision() const {
        if (error) return {error};
        BY_HANDLE_FILE_INFORMATION info{};
        FILE_BASIC_INFO basic{};
        if (!GetFileInformationByHandle(handle, &info) ||
            !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
            return {{static_cast<int>(GetLastError()), std::system_category()}};
        if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            GetFileType(handle) != FILE_TYPE_DISK || info.nNumberOfLinks != 1)
            return {std::make_error_code(std::errc::invalid_argument)};
        return {{}, {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                     info.nFileSizeHigh, info.nFileSizeLow, uint64_t(basic.LastWriteTime.QuadPart),
                     uint64_t(basic.ChangeTime.QuadPart)}};
    }

    // A read-only file or an ACL can prohibit a write even when the
    // containing directory permits replacement.
    static bool preserve_access(const fs::path& path, std::FILE*) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h);
        return true;
    }
#else
    static bool preserve_access(const fs::path& path, std::FILE* stage) {
        const int fd = ::open(path.c_str(), O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat info{};
        const bool ok = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
                        ::fchmod(::fileno(stage), info.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)) == 0;
        ::close(fd);
        return ok;
    }

    static Revision revision(const struct stat& info) {
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
            return {std::make_error_code(std::errc::invalid_argument)};
#ifdef __APPLE__
        const auto& modified = info.st_mtimespec;
        const auto& changed = info.st_ctimespec;
#else
        const auto& modified = info.st_mtim;
        const auto& changed = info.st_ctim;
#endif
        return {{}, {uint64_t(info.st_dev), uint64_t(info.st_ino), uint64_t(info.st_size),
                     uint64_t(modified.tv_sec), uint64_t(modified.tv_nsec),
                     uint64_t(changed.tv_sec), uint64_t(changed.tv_nsec)}};
    }

#endif
};

DesktopSettings::Revision DesktopSettings::inspect(const fs::path& path) {
    // Use identity and change time as well as size and modification time.
#ifdef _WIN32
    return File(path).revision();
#else
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) return {{errno, std::generic_category()}};
    return File::revision(info);
#endif
}

void DesktopSettings::start(const fs::path& folder) {
    std::error_code ec;
    folder_ = fs::weakly_canonical(folder, ec);
    if (ec) folder_ = folder;
    // The settings folder belongs to the app. A linked file can point outside it.
    caliper::remove_old_stages(folder_, caliper::publication_start);
    path_ = folder_ / kSettings;
    load(inspect(path_));
    if (!revision_.missing()) return;

    const auto marker = fs::symlink_status(folder_ / kMigrated, ec);
    if (marker.type() != fs::file_type::not_found) return;
    std::string text;
    Json old;
    int64_t steps;
    if (caliper_workspace::read_regular(folder_, kLegacy, kMaxBytes, text) ||
        !Json::parse(text.data(), text.size(), &old, nullptr) || !old.is_object()) return;
    const auto* size = old.find("half_steps");
    if (!size || !size->get_i64(&steps) || steps < zoom_.minimum || steps > zoom_.maximum) return;
    sternbild::DesktopZoom migrated{static_cast<int>(steps)};
    write(Json::object_of({{kSize, migrated.percent()}}), true);
}

void DesktopSettings::refresh() {
    const auto current = inspect(path_);
    if (!(current == revision_)) load(current);
}

void DesktopSettings::load(const Revision& revision) {
    revision_ = revision;
    zoom_ = {};
    note_.clear();
    text_.clear();
    readable_ = revision.missing();
    if (readable_) return;

    const auto error = revision.error ? revision.error
                                      : caliper::read_whole_file(path_, kMaxBytes, text_);
    if (error || !(inspect(path_) == revision)) {
        note_ = error == std::errc::file_too_large ? "Reduce the size of settings.json."
                                                 : "Check read access for settings.json.";
        return;
    }

    Json object;
    if (!Json::parse(text_.data(), text_.size(), &object, nullptr) || !object.is_object()) {
        note_ = "Fix the JSON object in settings.json.";
        return;
    }
    if (!numbers_round_trip(text_)) {
        note_ = "Fix out-of-range numbers in settings.json.";
        return;
    }
    if (const auto* size = object.find(kSize)) {
        int64_t percent;
        if (size->get_i64(&percent)) {
            for (int step = zoom_.minimum; step <= zoom_.maximum; ++step) {
                const sternbild::DesktopZoom choice{step};
                if (choice.percent() == percent) {
                    zoom_ = choice;
                    readable_ = true;
                    return;
                }
            }
        }
        note_ = "Fix interface_size in settings.json.";
        return;
    }
    readable_ = true;
}

void DesktopSettings::set_zoom(sternbild::DesktopZoom zoom) {
    if (!readable_ || zoom.half_steps == zoom_.half_steps) return;
    Json object = Json::object();
    if (!revision_.missing() && !Json::parse(text_.data(), text_.size(), &object, nullptr)) return;
    object.set(kSize, zoom.percent());
    write(object, false);
}

void DesktopSettings::write(const Json& object, bool migrate) {
    const std::string output = object.dump() + '\n';
    if (output.size() > kMaxBytes) {
        note_ = "Reduce the size of settings.json.";
        return;
    }
    std::error_code ec;
    const auto target = caliper::settings_destination(path_, ec);
    caliper::WholeFile stage;
    // Zoom changes run on the frame thread. Retain the access mode of
    // an existing document before the first byte enters the new file.
    bool failed = ec || stage.create(target, caliper::FileDurability::process) ||
                  (!revision_.missing() && !File::preserve_access(target, stage.stream())) ||
                  std::fwrite(output.data(), 1, output.size(), stage.stream()) != output.size() || stage.finish();
    const auto current = inspect(path_);
    if (!(current == revision_)) {
        load(current);
        return;
    }
    if (!failed) {
        ec = current.missing() ? stage.publish_new() : stage.publish();
        if (!ec && migrate) fs::create_directory(folder_ / kMigrated, ec);
        failed = ec && ec != std::errc::file_exists;
    }
    load(inspect(path_));
    if (failed && note_.empty()) note_ = kWriteError;
}

}  // namespace caliper_host
