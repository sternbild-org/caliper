// What the live tests of both hosts share. The end of this file names the parts that each
// host defines in platform/test_live_{mac,linux}.cpp.
#pragma once

#include "../../../../tests/support/gpu_skip.h"
#include "../../../../tests/support/live_viewer.h"
#include "../../../../tests/support/other_process.h"

#include "compute/live/discovery.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

#include <sys/resource.h>
#include <sys/un.h>

using namespace caliper_live;

namespace live_test {

using caliper_test::transfer;
using caliper_test::Viewer;
using StreamDesc = CaliperLiveViewDesc;
using Client = std::unique_ptr<CaliperLiveClient, decltype(&caliper_live_client_close)>;

// Runs one time, before or after the next new segment of this process gets its size.
inline std::function<void()> before_size, after_size;
inline void reach(std::function<void()>& point) {
    if (auto action = std::exchange(point, nullptr)) action();
}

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

struct Producer : caliper_test::OtherProcess {
    explicit Producer(const Session& session, const char* role = "--produce")
        : OtherProcess(role, session.root, session.token) {}
};

inline Viewer open_viewer(const Session& test, void* device) {
    std::string error;
    Viewer viewer = caliper_test::attach(test.root, test.token, device, &error);
    REQUIRE_MESSAGE(viewer, error);
    return viewer;
}

inline SessionPaths files_of(const Session& test) { return session_paths(sessions_dir(test.root), test.token); }

// What the folder of the sessions holds, without the lock of the folder.
inline std::vector<std::string> session_files(const Session& test) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(sessions_dir(test.root)))
        if (entry.path().filename() != ".lock") names.push_back(entry.path().filename());
    return names;
}

inline int listed(const Session& test) { return caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0); }

inline SessionState listed_state(const Session& test) {
    std::vector<SessionEntry> entries;
    REQUIRE(list_runs(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    return session_state(entries[0]);
}

// ---- each host defines these

// False on macOS: a Metal buffer has no valid memory in a fork child. The buffers of
// Linux are plain mappings.
extern const bool kForkKeepsDevice;
bool prepare_producer();
// Start a child of the producer that does the work and ends. The work returns and calls no
// _exit(). The command 'c' makes a child without the fork handlers where the host has a call
// for it.
pid_t fork_producer(char command, const std::function<void()>& work);
// True when no process can open a segment of this process by a name.
bool segments_have_no_name();
// The device of the viewer. False when the host needs one and has none.
bool reader_device(std::shared_ptr<void>& device);
// The view that took the place of the one in `held`, after a check of the memory of `held`.
const SourceView* replaced_view(Viewer& reader, const Snapshot& held);
// The file names that a producer of version 2 gave its record on this host.
std::vector<std::string> version_2_records(int32_t pid, const std::string& token);
std::optional<int> extra_command(int argc, char** argv);

}  // namespace live_test
