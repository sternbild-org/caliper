#pragma once

#include "../../../../tests/support/gpu_skip.h"
#include "../../../../tests/support/platform/test_proc_posix.h"

#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <thread>
#include <utility>

#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>

using namespace caliper_live;

#include <optional>

namespace live_test {

using StreamDesc = CaliperLiveViewDesc;
inline const char* test_program = nullptr;
using Client = std::unique_ptr<CaliperLiveClient, decltype(&caliper_live_client_close)>;

struct Session {
    std::string root;
    std::string token;

    Session() {
        std::string path = (std::filesystem::temp_directory_path() / "caliper-live-posix-XXXXXX").string();
        REQUIRE(mkdtemp(path.data()) != nullptr);
        root = path;
        token = "a2-" + std::to_string(getpid()) + "-" + path.substr(path.size() - 6);
    }

    ~Session() {
        caliper_live_list_sessions_in(root.c_str(), nullptr, 0);
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

inline Client open_client(const char* root, const char* token) {
    CaliperLiveClientDesc desc{};
    desc.struct_size = sizeof desc;
    desc.data_dir = root;
    desc.session = token;
    return Client(caliper_live_client_open(&desc), caliper_live_client_close);
}

inline StreamDesc points(int64_t count) {
    StreamDesc d{};
    d.struct_size = sizeof d;
    d.name = "points";
    d.kind = CALIPER_LIVE_KIND_POINTS;
    d.dtype = CALIPER_DT_F32;
    d.ndim = 2;
    d.shape[0] = count;
    d.shape[1] = 3;
    d.aux_count = count;
    return d;
}

inline CaliperLiveSegmentInfo info(CaliperLiveSegment* segment) {
    CaliperLiveSegmentInfo i{};
    i.struct_size = sizeof i;
    caliper_live_segment_info(segment, &i);
    return i;
}

inline float* region(void* base, uint64_t offset) {
    return reinterpret_cast<float*>(static_cast<char*>(base) + offset);
}

inline bool publish(CaliperLiveSegment* segment, float value, uint64_t series_total = 0) {
    const int slot = caliper_live_segment_acquire(segment, nullptr);
    if (slot < 0) return false;
    const auto i = info(segment);
    if (i.viewer_reading_slot == (uint32_t)slot || i.viewer_prev_slot == (uint32_t)slot) return false;
    std::fill_n(region(i.host_ptr, i.slot_offset[slot]), i.payload_bytes / sizeof(float), value);
    if (i.aux_bytes)
        std::fill_n(region(i.host_ptr, i.aux_offset[slot]), i.aux_bytes / sizeof(float), value + 1);
    auto* stats = region(i.host_ptr, i.stats_offset[slot]);
    stats[0] = stats[1] = value;
    CaliperLivePublish p{};
    p.struct_size = sizeof p;
    p.stamp_ns = caliper_live_now_ns();
    p.series_total = series_total;
    if (i.kind == CALIPER_LIVE_KIND_POINTS) p.points_dims = 3;
    return caliper_live_segment_publish(segment, slot, &p) == 1;
}

inline bool transfer(int fd, char* byte, bool send) {
    ssize_t n;
    do { n = send ? write(fd, byte, 1) : read(fd, byte, 1); } while (n < 0 && errno == EINTR);
    return n == 1;
}

char** spawn_environment();
struct Producer {
    explicit Producer(const Session& session) {
        int channels[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, channels) == 0);
        fd = channels[0];
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addclose(&actions, channels[0]);
        posix_spawn_file_actions_adddup2(&actions, channels[1], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, channels[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, channels[1]);
        const char* args[] = {test_program, "--produce", session.root.c_str(), session.token.c_str(), nullptr};
        char** environment = spawn_environment();
        const int rc = posix_spawnp(&pid, test_program, &actions, nullptr,
                                    const_cast<char* const*>(args), environment);
        posix_spawn_file_actions_destroy(&actions);
        close(channels[1]);
        if (rc != 0) close(fd);
        REQUIRE(rc == 0);
    }

    ~Producer() {
        if (pid > 0) {
            caliper_test::end_child(pid);
            finish();
        }
        close(fd);
    }

    void expect_reply() {
        char reply = 0;
        REQUIRE(transfer(fd, &reply, false));
        REQUIRE(reply == '!');
    }

    void send(char command) { REQUIRE(transfer(fd, &command, true)); }

    int finish() {
        int status = 0;
        pid_t reaped;
        do { reaped = waitpid(pid, &status, 0); } while (reaped < 0 && errno == EINTR);
        pid = -1;
        return reaped < 0 ? -1 : status;
    }

    int fd = -1;
    pid_t pid = -1;
};

inline std::unique_ptr<Source> open_reader(const Session& test, void* device) {
    std::string error;
    auto reader = open_shm_source(test.token, device, &error, nullptr);
    REQUIRE_MESSAGE(reader, error);
    return reader;
}

inline std::string published_record(const Session& test) {
    CaliperLiveSessionInfo entry{};
    entry.struct_size = sizeof entry;
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &entry, 1) == 1);
    REQUIRE(entry.session == test.token);
    return entry.path;
}

struct MappedControl {
    explicit MappedControl(const std::string& token) {
        fd = shm_open(ctl_name(token).c_str(), O_RDWR, 0);
        REQUIRE(fd >= 0);
        void* p = mmap(nullptr, ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        REQUIRE(p != MAP_FAILED);
        mapping = own_mapping(p, ctl_bytes());
        ctl = static_cast<CaliperLiveControl*>(p);
    }
    ~MappedControl() { close(fd); }
    int fd = -1;
    std::shared_ptr<void> mapping;
    CaliperLiveControl* ctl = nullptr;
};

inline bool shm_exists(const std::string& name) {
    int fd = shm_open(name.c_str(), O_RDONLY, 0);
    if (fd < 0) return false;
    close(fd);
    return true;
}

bool prepare_producer();
int producer_command(char command, char& reply, Client& client, const char* token);
std::optional<int> extra_command(int argc, char** argv);
bool reader_device(std::shared_ptr<void>& device);
void check_record(const SessionFile& record);
void check_reader(const Session& test, Producer& child);
void sync_removed(Source& reader, std::vector<SourceView>* views, const Snapshot& next);
void check_legacy_record(const std::string& path);
void check_replacement(Client& replacement, StreamDesc& d, const std::string& replacement_path,
                       const SessionFile& reused);

}  // namespace live_test
