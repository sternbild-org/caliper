// A writer owns one sibling of the target until publication. The caller owns
// the folder and its lock. A failed write or rename leaves the target alone.
// A forced stop before the rename can leave the sibling under its temporary name.
#pragma once

#include <cstdio>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace caliper {

class WholeFile {
public:
    enum class State { open_failed, write_failed, ready, published };

    WholeFile(const std::filesystem::path& target, std::string_view bytes);
    // A checkpoint needs a sibling name that its recovery pass recognizes.
    WholeFile(const std::filesystem::path& target, std::string_view bytes,
              const std::filesystem::path& sibling);
    ~WholeFile();
    WholeFile(const WholeFile&) = delete;
    WholeFile& operator=(const WholeFile&) = delete;

    State state() const { return state_; }
    const std::filesystem::path& temporary_path() const { return temporary_; }
    // The checkpoint writer supplies its write-through replacement on Windows.
    using Replace = void(const std::filesystem::path&, const std::filesystem::path&, std::error_code&);
    std::error_code publish(Replace& replace = std::filesystem::rename);

private:
    static std::FILE* open_exclusive(const std::filesystem::path& path);

    std::filesystem::path target_;
    std::filesystem::path temporary_;
    State state_ = State::open_failed;
};

}  // namespace caliper
