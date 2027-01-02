#include "app/shell/desktop_settings.h"

#include "core/workspace/workspace_files.h"
#include "protocol/net/json.h"

#include <cerrno>
#include <cmath>
#include <random>
#include <string_view>

#include "settings_file.h"

namespace caliper_host {
namespace fs = std::filesystem;
using caliper_net::Json;

namespace {
constexpr char kLegacy[] = "desktop-zoom.json";
constexpr char kMigrated[] = ".desktop-zoom-migrated";
constexpr char kSize[] = "interface_size";
constexpr char kReduceSize[] = "Reduce the size of";
constexpr std::size_t kMaxBytes = 64 << 10;

std::string settings_note(const std::string& instruction) {
    return instruction + " " + DesktopSettings::kFileName + ".";
}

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

// Stage only new files, so an interruption during the write leaves the
// destination absent. Publish the complete file without replacing a peer's.
struct StagedSettings {
    fs::path dir;
    explicit StagedSettings(const fs::path& folder) {
        const auto candidate = folder / (".settings-write-" + std::to_string(std::random_device{}()));
        std::error_code ec;
        if (fs::create_directory(candidate, ec)) dir = candidate;
    }
    ~StagedSettings() {
        if (dir.empty()) return;
        std::error_code ec;
        fs::remove(dir / DesktopSettings::kFileName, ec);
        fs::remove(dir, ec);
    }

    bool publish(const fs::path& path, const std::string& text) const {
        if (dir.empty() || caliper_workspace::write_regular(
                dir.parent_path(), dir.filename() / DesktopSettings::kFileName, text))
            return false;
        return settings::publish(dir / DesktopSettings::kFileName, path);
    }
};
}  // namespace

void DesktopSettings::start(const fs::path& folder) {
    std::error_code ec;
    folder_ = fs::weakly_canonical(folder, ec);
    if (ec) folder_ = folder;
    path_ = folder_ / kFileName;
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
    if (retry_read_ || !(current == revision_)) load(current);
}

void DesktopSettings::load(const Revision& revision) {
    revision_ = revision;
    zoom_ = {};
    note_.clear();
    text_.clear();
    retry_read_ = false;
    readable_ = revision.missing();
    if (readable_) return;

    const auto error = revision.error ? revision.error
                                      : caliper_workspace::read_regular(folder_, kFileName, kMaxBytes, text_);
    if (error || !(inspect(path_) == revision)) {
        retry_read_ = !revision.error && error != std::errc::file_too_large;
        note_ = settings_note(error == std::errc::file_too_large ? kReduceSize : "Check read access for");
        return;
    }

    Json object;
    if (!Json::parse(text_.data(), text_.size(), &object, nullptr) || !object.is_object()) {
        note_ = settings_note("Fix the JSON object in");
        return;
    }
    if (!numbers_round_trip(text_)) {
        note_ = settings_note("Fix out-of-range numbers in");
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
        note_ = settings_note(std::string("Fix ") + kSize + " in");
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
        note_ = settings_note(kReduceSize);
        return;
    }
    const auto current = inspect(path_);
    if (!(current == revision_)) {
        load(current);
        return;
    }

    bool failed = false;
    if (current.missing()) {
        if (StagedSettings(folder_).publish(path_, output)) {
            if (migrate) {
                std::error_code ec;
                fs::create_directory(folder_ / kMigrated, ec);
                failed = bool(ec);
            }
        } else {
            failed = inspect(path_).missing();
        }
    } else {
        // Read and write through the same handle. If the path changes after
        // these checks, this handle cannot write into the replacement.
        const File file(path_);
        const auto opened = file.revision();
        if (opened.error) {
            failed = inspect(path_) == current;
        } else if (opened == current) {
            std::string contents(text_.size() + 1, '\0');
            const auto count = file.read(contents);
            if (file.revision() == opened && inspect(path_) == opened) {
                failed = count < 0;
                if (count == static_cast<std::ptrdiff_t>(text_.size()) &&
                    std::string_view(contents.data(), text_.size()) == text_)
                    failed = !file.write(output, text_.size());
            }
        }
    }
    load(inspect(path_));
    if (failed && note_.empty()) note_ = settings_note("Check write access for");
}

}  // namespace caliper_host
