// One owner holds a new file until publication. Each reader keeps the
// handle that it opened. Failures report an error and expose no prefix.
#include "protocol/platform/whole_file_state.h"

#include <cerrno>
#include <utility>
#include <algorithm>

namespace caliper {
namespace fs = std::filesystem;


WholeFile::WholeFile() = default;
WholeFile::~WholeFile() = default;
WholeFile::WholeFile(WholeFile&&) noexcept = default;
WholeFile& WholeFile::operator=(WholeFile&&) noexcept = default;

std::FILE* WholeFile::stream() const { return state_->out; }

std::error_code WholeFile::finish() {
    if (!state_) return std::make_error_code(std::errc::bad_file_descriptor);
    auto& s = *state_;
    if (!s.out) return s.error;
    if (std::fflush(s.out) || std::ferror(s.out)) s.error = std::make_error_code(std::errc::io_error);
    if (!s.error && s.durability == FileDurability::disk) s.error = s.sync();
    if (std::fclose(s.out) && !s.error) s.error = std::make_error_code(std::errc::io_error);
    s.out = nullptr;
    return s.error;
}

std::FILE* open_shared_reader(const fs::path& path);

std::error_code read_whole_file(const fs::path& path, std::size_t max_bytes, std::string& out) {
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(open_shared_reader(path), &std::fclose);
    if (!file) return {errno, std::generic_category()};
    std::string text;
    char bytes[BUFSIZ];
    while (auto count = std::fread(bytes, 1, std::min(sizeof bytes - 1, max_bytes - text.size()) + 1, file.get())) {
        if (count > max_bytes - text.size()) return std::make_error_code(std::errc::file_too_large);
        text.append(bytes, count);
    }
    if (std::ferror(file.get())) return std::make_error_code(std::errc::io_error);
    out = std::move(text);
    return {};
}

std::error_code write_whole_file(const fs::path& target, const FileFill& fill, FileDurability durability,
                                 FileAccess access) {
    WholeFile file;
    if (auto ec = file.create(target, durability, access)) return ec;
    if (!fill(file.stream())) return std::make_error_code(std::errc::io_error);
    return file.publish();
}

std::error_code write_whole_file(const fs::path& target, std::string_view bytes, FileDurability durability,
                                 FileAccess access) {
    return write_whole_file(
        target, [&](std::FILE* out) { return std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size(); },
        durability, access);
}

}  // namespace caliper
