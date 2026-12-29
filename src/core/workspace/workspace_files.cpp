#include "core/workspace/workspace_files.h"
#include "core/workspace/platform/files.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>

namespace caliper_workspace {
namespace fs = std::filesystem;

bool valid_bundled_file(const std::string& name, const std::string& digest) {
    if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    if (name.empty() || name.find('\\') != std::string::npos || name.find('\0') != std::string::npos) return false;
    const auto rel = fs::u8path(name);
    if (rel.has_root_path()) return false;
    for (const auto& part : rel)
        if (part.empty() || part == "." || part == "..") return false;
    return true;
}

using namespace files;

std::error_code ParentDirectory::open(const fs::path& root, const fs::path& relative, bool create) {
    if (relative.empty() || relative.has_root_path()) return std::make_error_code(std::errc::invalid_argument);
    for (const auto& part : relative)
        if (part == "." || part == ".." || part.empty()) return std::make_error_code(std::errc::invalid_argument);
    return pin(*this, root, relative.parent_path(), create);
}

struct WorkspaceLock::Lock {
    FileHandle file;
};

WorkspaceLock::WorkspaceLock(const fs::path& workspace, std::error_code& ec, const fs::path& relative, bool wait,
                             caliper_builder::JobControl* control) {
    // A platform lock must obey the same rule even if a caller omits the wait option.
    wait = wait && may_wait_;
    ParentDirectory parent;
    ec = parent.open(workspace, relative / ".caliper-files.lock", false);
    if (ec) return;
    lock_ = std::make_unique<Lock>();
    lock_file(parent, wait, lock_->file, ec, control);
}

WorkspaceLock::~WorkspaceLock() = default;

std::unique_ptr<WorkspaceLock> lock_demo(const fs::path& demo, std::error_code& ec) {
    const auto root = demo.parent_path().parent_path();
    const auto relative = fs::path(".caliper-demo-locks") / demo.filename();
    fs::create_directories(root, ec);
    if (!ec) ec = ensure_directory(root, relative);
    if (ec) return {};
    return std::make_unique<WorkspaceLock>(root, ec, relative, false);
}

std::unique_ptr<WorkspaceLock> lock_session(const fs::path& workspace, std::error_code& ec) {
    const auto path = fs::absolute(workspace, ec);
    if (ec) return {};
    const auto root = fs::weakly_canonical(path, ec);
    if (ec) return {};
    // A session can open the installation itself or the app's workspace below it.
    const auto named = [](const fs::path& path, const char* name) {
        std::error_code ignored;
        return path.filename() == name || fs::equivalent(path, path.parent_path() / name, ignored);
    };
    auto demo = root.has_filename() ? root : root.parent_path();
    if (named(demo, "workspace") && !named(demo.parent_path(), "demos")) demo = demo.parent_path();
    std::unique_ptr<WorkspaceLock> admission;
    if (named(demo.parent_path(), "demos")) admission = lock_demo(demo, ec);
    if (!ec) fs::create_directories(root, ec);
    if (!ec) ec = ensure_directory(root, "session");
    if (ec) return {};
    return std::make_unique<WorkspaceLock>(root, ec, "session", false);
}

namespace {
std::error_code open_regular(const fs::path& root, const fs::path& relative, FileHandle& file, std::uintmax_t& size,
                             bool append = false) {
    ParentDirectory parent;
    if (auto ec = parent.open(root, relative, false)) return ec;
    return open_file(parent, relative.filename(), append, file, size);
}
} // namespace

std::error_code ensure_directory(const fs::path& root, const fs::path& relative) {
    ParentDirectory parent;
    return parent.open(root, relative / "entry", true);
}

std::error_code read_regular(const fs::path& root, const fs::path& relative, std::size_t limit, std::string& text) {
    FileHandle file;
    std::uintmax_t size;
    if (auto ec = open_regular(root, relative, file, size)) return ec;
    if (size > limit) return std::make_error_code(std::errc::file_too_large);
    std::array<char, 8192> buffer;
    std::string result;
    for (;;) {
        size_t n = 0;
        if (auto ec = read_bytes(file, buffer.data(), buffer.size(), n)) return ec;
        if (!n) break;
        if (static_cast<std::size_t>(n) > limit - result.size()) return std::make_error_code(std::errc::file_too_large);
        result.append(buffer.data(), static_cast<std::size_t>(n));
    }
    text = std::move(result);
    return {};
}

// The caller holds the workspace lock. Create the temporary file exclusively,
// then publish it relative to the same pinned parent as the destination.
namespace {

using Writer = std::function<bool(FILE*)>;

std::error_code write_atomic(const fs::path& root, const fs::path& relative, const Writer& write, FileAccess access) {
    ParentDirectory parent;
    if (auto ec = parent.open(root, relative, true)) return ec;
    const auto name = relative.filename();
    const fs::path temp = ".caliper-file-" + std::to_string(std::random_device{}());
    TempFile file;
    if (auto ec = begin_write(parent, name, temp, access, file)) return ec;
    std::error_code ec;
    FILE* out = file_stream(file, "wb");
    if (!out) ec = std::make_error_code(std::errc::io_error);
    else {
        const bool ok = write(out);
        if (std::fclose(out) || !ok) ec = std::make_error_code(std::errc::io_error);
    }
    return finish_write(parent, name, temp, access, file, ec);
}
} // namespace

std::error_code write_regular(const fs::path& root, const fs::path& relative, const std::string& text, FileAccess access) {
    return write_atomic(root, relative, [&](FILE* out) {
        return std::fwrite(text.data(), 1, text.size(), out) == text.size();
    }, access);
}

std::error_code append_private(const fs::path& root, const fs::path& relative, const std::string& text) {
    FileHandle file;
    std::uintmax_t size;
    if (auto ec = open_regular(root, relative, file, size, true)) return ec;
    FILE* out = file_stream(file, "ab");
    if (!out) return last_error();
    const bool ok = std::fwrite(text.data(), 1, text.size(), out) == text.size();
    if (std::fclose(out) || !ok) return std::make_error_code(std::errc::io_error);
    return {};
}

std::error_code read_regular(const fs::path& root, const fs::path& relative, const StreamRead& read) {
    FileHandle file;
    std::uintmax_t size;
    if (auto ec = open_regular(root, relative, file, size)) return ec;
    std::unique_ptr<FILE, decltype(&std::fclose)> in(file_stream(file, "rb"), &std::fclose);
    if (!in) return std::make_error_code(std::errc::io_error);
    return read(in.get(), size);
}

std::error_code copy_regular(const fs::path& source_root, const fs::path& from, const fs::path& dest_root,
                             const fs::path& to, const StreamCopy& copy, FileAccess access) {
    return read_regular(source_root, from, [&](FILE* in, std::uintmax_t size) {
        return write_atomic(dest_root, to, [&](FILE* out) { return copy(in, out, size); }, access);
    });
}

namespace {


constexpr char marker_name[] = ".caliper-owner";
constexpr char marker_text[] = "Caliper instrument staging\n";
constexpr char stage_prefix[] = "caliper-";
bool stage_name(const fs::path& path) {
    const auto name = path.filename().u8string();
    constexpr auto prefix_size = sizeof(stage_prefix) - 1;
    if (name.size() != prefix_size + 32 || !std::equal(stage_prefix, stage_prefix + prefix_size, name.begin())) return false;
    return std::all_of(name.begin() + prefix_size, name.end(), [](auto c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
} // namespace

std::error_code make_stage(const fs::path& root, fs::path& stage) {
    std::random_device random;
    std::string name = stage_prefix;
    for (int i = 0; i < 4; ++i) {
        const auto value = static_cast<std::uint32_t>(random());
        for (int shift = 28; shift >= 0; shift -= 4)
            name += "0123456789abcdef"[(value >> shift) & 15];
    }
    stage = fs::path("instruments") / ".staging" / name;
    ParentDirectory parent;
    if (auto ec = parent.open(root, stage, true)) return ec;
    if (auto ec = create_stage(parent, name)) return ec;
    return write_regular(root, stage / marker_name, marker_text);
}

std::error_code move_directory(const fs::path& root, const fs::path& from, const fs::path& to) {
    ParentDirectory source, dest;
    if (auto ec = source.open(root, from, false)) return ec;
    if (auto ec = dest.open(root, to, false)) return ec;
    const auto a = from.filename(), b = to.filename();
    return move_exclusive(source, a, dest, b);
}

static std::error_code remove_entry(const fs::path& root, const fs::path& relative, bool directory) {
    ParentDirectory parent;
    if (auto ec = parent.open(root, relative, false)) return ec;
    const auto name = relative.filename();
    if (auto ec = check_entry(parent, name, directory)) return ec;
    return unlink_entry(parent, name, directory);
}

std::error_code remove_regular(const fs::path& root, const fs::path& relative) { return remove_entry(root, relative, false); }
std::error_code remove_empty_directory(const fs::path& root, const fs::path& relative) { return remove_entry(root, relative, true); }

static std::error_code discard_directory(const fs::path& root, const fs::path& stage, bool marker_only) {
    ParentDirectory parent;
    if (auto ec = parent.open(root, stage, false)) return ec;
    {
        ParentDirectory dir;
        if (auto ec = dir.open(root, stage / "entry", false)) return ec;
        std::vector<fs::path> names;
        if (auto ec = directory_names(dir, names)) return ec;
        // Each private folder contains at most the saved pair, including any incomplete temporary write.
        if ((marker_only && names != std::vector<fs::path>{marker_name}) || names.size() > 2) return std::make_error_code(std::errc::directory_not_empty);
        for (const auto& name : names) {
            if (auto ec = check_entry(dir, name, false)) return ec;
        }
        for (const auto& name : names) {
            if (auto ec = unlink_entry(dir, name, false)) return ec;
        }
    }
    return unlink_entry(parent, stage.filename(), true);
}

std::error_code discard_stage(const fs::path& root, const fs::path& stage) {
    if (stage.parent_path() != fs::path("instruments") / ".staging" || !stage_name(stage))
        return std::make_error_code(std::errc::invalid_argument);
    std::string marker;
    if (read_regular(root, stage / marker_name, sizeof(marker_text) - 1, marker) || marker != marker_text)
        return {};  // An entry without our regular marker belongs to the user.
    auto ec = discard_directory(root, stage / kStageFiles, false);
    if (ec && ec != std::errc::no_such_file_or_directory) return ec;
    return discard_directory(root, stage, true);
}

std::error_code clean_instrument_staging(const fs::path& root) {
    const auto staging = fs::path("instruments") / ".staging";
    std::error_code ec;
    // A workspace without a staging folder needs no lock.
    ParentDirectory dir;
    ec = dir.open(root, staging / "entry", false);
    if (ec == std::errc::no_such_file_or_directory) return {};
    if (ec) return ec;
    WorkspaceLock lock(root, ec);
    if (ec) return ec;
    std::vector<fs::path> names;
    if (auto error = directory_names(dir, names)) return error;
    for (const auto& name : names) {
        if (stage_name(name)) {
            if (auto error = discard_stage(root, staging / name)) return error;
        }
    }
    return {};
}
}  // namespace caliper_workspace
