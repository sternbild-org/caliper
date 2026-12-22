// One way to publish a file that a second process reads. The helper writes the
// content to a new file in the folder of the target and renames the new file
// over the target. POSIX defines that rename as one atomic step, thus a reader
// opens the old file or the new file, and never a part of either. Code
// Conventions, State Changes and Threads, states the rule (Whole publication).
//
// Each call owns its stage and takes no lock. A writer that changes a file in
// several steps, such as a read, a merge and a write, holds its own lock or its
// claim around the call, and the helper makes only the last step visible.
#pragma once

#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace caliper {

// How long the new content must last. The writer of each kind of file chooses one
// and states its reason at the call.
enum class FileDurability {
    // Visible whole to each other process of the machine, with no flush to the
    // disk. For content that has no use after a crash of the machine, such as the
    // port and the token of a running process: after the crash, that process is
    // gone, and its readers must find no live process in any case.
    process,
    // On the disk when the call returns: the new file before the rename, and the
    // folder entry after it. For data of a person, such as a document, a setting
    // or a checkpoint, which a person expects to find again after a crash.
    disk,
};

// Who can open the new file. On POSIX, owner creates it with mode 0600, and
// everyone with mode 0666 under the umask of the process. The mode applies at
// creation, thus no other user can open private content before the rename. On
// Windows, the new file takes the access rules of its folder in both cases.
enum class FileAccess { everyone, owner };

// Writes the content of an open file. It returns false on an error.
using FileFill = std::function<bool(std::FILE*)>;

// One owner and no shared lock. The stream belongs to the stage. finish()
// closes it before a store commit. The destructor removes an unpublished
// stage. publish_new() never overwrites an existing entry.
class WholeFile {
public:
    WholeFile();
    ~WholeFile();
    WholeFile(WholeFile&&) noexcept;
    WholeFile& operator=(WholeFile&&) noexcept;

    std::error_code create(const std::filesystem::path& target, FileDurability durability,
                           FileAccess access = FileAccess::everyone);
    std::FILE* stream() const;
    std::error_code finish();
    std::error_code publish() { return commit(false); }
    std::error_code publish_new() { return commit(true); }

private:
    struct State;
    std::unique_ptr<State> state_;
    std::error_code commit(bool exclusive);
    std::error_code create_at(int, const std::filesystem::path&, FileDurability, FileAccess);
    friend std::error_code write_whole_file_at(int, const std::filesystem::path&, const FileFill&,
                                                FileDurability, FileAccess);
};

// At folder open, the owner can remove abandoned stages that predate this
// process. Never sweep an export folder or the target folder of a link.
extern const std::filesystem::file_time_type publication_start;
void remove_old_stages(const std::filesystem::path& folder, std::filesystem::file_time_type start);

// Only a setting that a person edits follows a link at its final name.
// Keep the lock beside the original name and publish beside the destination.
std::filesystem::path settings_destination(const std::filesystem::path& path, std::error_code& error);

// Publish a complete stage without replacing another writer's entry.
std::error_code publish_new_entry(const std::filesystem::path& stage, const std::filesystem::path& target);

// Read through a single handle. Windows shares delete access with the writer.
// Refuse a file above the caller's bound without returning a prefix.
std::error_code read_whole_file(const std::filesystem::path& path, std::size_t max_bytes, std::string& out);

// Writes the content to a new file in the folder of `target`, then renames that
// file over `target`. An empty error code is success. On an error, `target` is as
// it was and the new file is removed. One error comes after the rename: when the
// sync of the folder fails for FileDurability::disk, `target` holds the new
// content, but a crash of the machine can bring back the old entry. The folder
// must exist, because the folder belongs to the caller and not to one file.
//
// The new file has the name `.<target name>.<16 hexadecimal digits>.tmp`. A crash
// of the process between its creation and the rename leaves it in the folder.
// The caller can remove old stages when it opens a folder that it owns.
std::error_code write_whole_file(const std::filesystem::path& target, std::string_view bytes,
                                 FileDurability durability, FileAccess access = FileAccess::everyone);
std::error_code write_whole_file(const std::filesystem::path& target, const FileFill& fill,
                                 FileDurability durability, FileAccess access = FileAccess::everyone);

}  // namespace caliper
