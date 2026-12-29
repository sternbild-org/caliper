// Publish closed files by name. A caller can sync the sibling before publication.
#include "protocol/platform/whole_file.h"

#include "protocol/base/process_info.h"

#include <atomic>
#include <cstdio>
#include <string>

namespace caliper {
namespace fs = std::filesystem;

static fs::path sibling_path(fs::path target) {
    // The process ID separates processes and the sequence separates concurrent calls.
    // Exclusive creation also protects a sibling left by an earlier process with this ID.
    static std::atomic<unsigned long long> sequence{0};
    target += ".tmp-" + std::to_string(platform::process_id()) + "-" + std::to_string(++sequence);
    return target;
}

WholeFile::WholeFile(const fs::path& target, std::string_view bytes)
    : WholeFile(target, bytes, sibling_path(target)) {}

WholeFile::WholeFile(const fs::path& target, std::string_view bytes, const fs::path& sibling)
    : target_(target), temporary_(sibling) {
    auto* file = open_exclusive(temporary_);
    if (!file) return;
    const bool written = bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const bool flushed = std::fflush(file) == 0 && !std::ferror(file);
    const bool closed = std::fclose(file) == 0;
    state_ = written && flushed && closed ? State::ready : State::write_failed;
}

WholeFile::~WholeFile() {
    if (state_ == State::ready || state_ == State::write_failed) {
        std::error_code ignored;
        fs::remove(temporary_, ignored);
    }
}

std::error_code WholeFile::publish(Replace& replace) {
    if (state_ != State::ready) return std::make_error_code(std::errc::io_error);
    std::error_code ec;
    replace(temporary_, target_, ec);
    if (!ec) state_ = State::published;
    return ec;
}

}  // namespace caliper
