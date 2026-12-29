// Publish closed files by name. These callers need no disk sync.
#include "protocol/platform/whole_file.h"

#include "protocol/base/process_info.h"
#include "protocol/base/write_file.h"

#include <atomic>
#include <cstdio>
#include <string>

namespace caliper {
namespace fs = std::filesystem;

WholeFile::WholeFile(const fs::path& target, std::string_view bytes) : target_(target), temporary_(target) {
    // The process ID separates processes and the sequence separates concurrent calls.
    // Exclusive creation also protects a sibling left by an earlier process with this ID.
    static std::atomic<unsigned long long> sequence{0};
    temporary_ += ".tmp-" + std::to_string(platform::process_id()) + "-" + std::to_string(++sequence);
    auto* file = std::fopen(temporary_.string().c_str(), "wbx");
    if (!file) return;
    state_ = State::write_failed;
    // The byte writer checks the stream after close, which flushes its buffer.
    if (std::fclose(file) == 0 && write_complete_file(temporary_, bytes)) state_ = State::ready;
}

WholeFile::~WholeFile() {
    if (state_ == State::ready || state_ == State::write_failed) {
        std::error_code ignored;
        fs::remove(temporary_, ignored);
    }
}

std::error_code WholeFile::publish() {
    if (state_ != State::ready) return std::make_error_code(std::errc::io_error);
    std::error_code ec;
    fs::rename(temporary_, target_, ec);
    if (!ec) state_ = State::published;
    return ec;
}

}  // namespace caliper
