#include "compute/live/tests/live_fixture.h"
#include "compute/device/device_adapter.h"
#include "compute/live/live_stream_discovery.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cstdarg>
#include <dlfcn.h>

// The program gives its own definitions of two system calls to the client that it contains.
static std::vector<std::string> segment_names;   // the name of each shm_open() call
extern "C" int shm_open(const char* name, int flags, ...) {
    va_list rest;
    va_start(rest, flags);
    const int mode = va_arg(rest, int);
    va_end(rest);
    static const auto real = reinterpret_cast<int (*)(const char*, int, ...)>(dlsym(RTLD_NEXT, "shm_open"));
    segment_names.push_back(name);
    return real(name, flags, mode);
}
extern "C" int ftruncate(int fd, off_t len) {
    static const auto real = reinterpret_cast<int (*)(int, off_t)>(dlsym(RTLD_NEXT, "ftruncate"));
    live_test::reach(live_test::before_size);
    const int result = real(fd, len);
    live_test::reach(live_test::after_size);
    return result;
}

namespace live_test {

const bool kForkKeepsDevice = false;

bool prepare_producer() { return true; }
pid_t fork_producer(char, const std::function<void()>& work) {
    const pid_t pid = fork();
    if (pid) return pid;
    work();
    _exit(0);
}

bool segments_have_no_name() {
    const auto names = segment_names;
    return !names.empty() && std::all_of(names.begin(), names.end(), [](const std::string& name) {
        const int fd = shm_open(name.c_str(), O_RDWR, 0);
        if (fd >= 0) close(fd);
        return fd < 0 && errno == ENOENT;
    });
}

bool reader_device(std::shared_ptr<void>& device) {
    if (!caliper_test::force_no_gpu()) device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).native_device(nullptr, nullptr).handle;
    return static_cast<bool>(device);
}

const SourceView* replaced_view(Viewer& reader, const Snapshot& held) {
    CHECK(held.device == CALIPER_DEV_METAL);
    CHECK(held.memory.kind == caliper::device::ExternalKind::NativeBuffer);
    std::unique_ptr<const void, decltype(&CFRelease)> keep(CFRetain(held.memory.handle), CFRelease);
    const auto* view = reader.view("points");
    CHECK(*region(held.host_base, held.byte_offset) == 22);
    return view;
}

// The second session of a process had the token in the name of its record.
std::vector<std::string> version_2_records(int32_t pid, const std::string& token) {
    return {std::to_string(pid) + ".json", std::to_string(pid) + "-" + token + ".json"};
}

std::optional<int> extra_command(int, char**) { return std::nullopt; }

}  // namespace live_test

TEST_CASE("live/posix: stream discovery removes only a temporary record in the form of its writer") {
    const live_test::Session test;
    const std::filesystem::path folder = streams_dir(test.root);
    REQUIRE(std::filesystem::create_directories(folder));
    // The ID of a process that has ended and has no parent that waits for it.
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) _exit(0);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE_FALSE(pid_alive(child));

    const std::string ended = std::to_string(child), record = ended + ".json.tmp." + ended;
    const std::string own = std::to_string(getpid());
    const std::vector<std::string> kept = {
        record + ".notes", record + "0notes", "notes-" + record, "notes.json.tmp." + ended, "0" + record,
        ended + ".json.tmp.0" + ended, ended + ".json.tmp.", own + ".json.tmp." + ended,
        own + ".json.tmp." + own,   // the writer of this record runs
    };
    for (const auto& name : kept) std::ofstream(folder / name) << "text";
    std::ofstream(folder / record) << "text";

    std::vector<SessionEntry> entries;
    std::string error;
    REQUIRE_MESSAGE(list_streams(test.root, &entries, &error), error);
    CHECK(entries.empty());
    CHECK_FALSE(std::filesystem::exists(folder / record));
    for (const auto& name : kept) CHECK_MESSAGE(std::filesystem::exists(folder / name), name);
}
