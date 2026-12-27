// The live session protocol through the real client and reader, without an app.
#define DOCTEST_CONFIG_IMPLEMENT
#include "live_fixture.h"

#ifdef CALIPER_TEST_LIVE_CUDA
#include "compute/live/stream_slot.h"
#include "compute/device/cuda/cuda_driver.h"

#include <cuda_runtime_api.h>
#include <deque>
#include <map>
#include <optional>
#include <string_view>

bool prepare_digest();
bool launch_digest(cudaStream_t, const void*, size_t, uint64_t*);
#endif

using namespace live_test;

namespace {
bool heartbeat_arrived(const Client& client) {
    int32_t viewer = 0;
    uint64_t age = UINT64_MAX;   // no heartbeat
    return caliper_live_client_viewer(client.get(), &viewer, &age) == 1 && viewer == getppid() && age != UINT64_MAX;
}

int producer(const char* root, const char* token) {
    if (!prepare_producer()) return 1;
    auto client = open_client(root, token);
    if (!client) return 1;
    auto d = points(2);
    auto* view = caliper_live_client_add_view(client.get(), &d);
    d.name = "series";
    d.kind = CALIPER_LIVE_KIND_SERIES;
    d.ndim = 1;
    d.shape[0] = 4;
    d.aux_count = 0;
    auto* series = caliper_live_client_add_view(client.get(), &d);
    if (!view || !series || !publish(view, 11) || !publish(series, 3, 4)) return 1;
    char reply = '!';
    char command;
    if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    while (transfer(STDIN_FILENO, &command, false)) {
        if (producer_command(command, reply, client, token)) return 1;
        if (command == 'q') return caliper_live_client_attached(client.get()) ? 1 : 0;
        // The heartbeat of the reader came here. The attached state would also need it to be younger than one window.
        if (command == 'p' && (!heartbeat_arrived(client) || !publish(view, 22))) return 1;
        if (command == 'r') {
            caliper_live_segment_retain(view);
            const auto old = info(view);
            const bool ok = caliper_live_client_remove_view(client.get(), view) &&
                            *region(old.host_ptr, old.slot_offset[old.published_slot]) == 22;
            caliper_live_segment_release(view);
            if (!ok) return 1;
            d = points(3);
            view = caliper_live_client_add_view(client.get(), &d);
            if (!view || !publish(view, 33)) return 1;
        }
        if (!transfer(STDOUT_FILENO, &reply, true)) return 1;
    }
    return 1;
}

#ifdef CALIPER_TEST_LIVE_CUDA
uint64_t fnv1a(const void* data, size_t bytes) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a 64-bit offset basis, as in the kernel
    for (size_t i = 0; i < bytes; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ULL;
    return hash;
}

// One CUDA read held behind a host function on the reader stream. The producer
// and other readers can act before the kernels read the slot. The gate opens
// on release() or destruction. Each kernel returns the address it read and
// the digest of its span.
struct HeldRead {
    StreamSlot slot;
    uint64_t results[3][2] = {};
    uint64_t cpu[3] = {};
    std::promise<void> gate;
    std::shared_future<void> opened = gate.get_future().share();
    bool released = false;
    std::unique_ptr<Read> work;   // the last member: it drains before the gate goes

    ~HeldRead() { release(); }

    void release() {
        if (!std::exchange(released, true)) gate.set_value();
    }

    bool submit(const StreamSlot& input, void* stream) {
        slot = input;
        auto queue = static_cast<cudaStream_t>(stream);
        // The host function only waits for the gate. No CUDA call or timed
        // kernel decides when the read can start.
        auto hold = [](void* p) {
            auto* read = static_cast<HeldRead*>(p);
            read->opened.wait();
        };
        if (cudaLaunchHostFunc(queue, hold, this) != cudaSuccess) return false;
        size_t i = 0;
        for (auto span : {slot.payload, slot.aux, slot.stats}) {
            if (!launch_digest(queue, span.data, span.bytes, results[i++])) {
                release();
                return false;
            }
        }
        return true;
    }

    // Open the gate and wait for the kernels. Each kernel must have read the
    // reader's own address. The digests stay for the caller to compare.
    bool finish() {
        if (work->poll() != ReadStatus::Pending) return false;
        release();
        if (!work->wait() || work->poll() != ReadStatus::Complete) return false;
        size_t i = 0;
        for (auto span : {slot.payload, slot.aux, slot.stats}) {
            if (results[i][0] != reinterpret_cast<uintptr_t>(span.data)) return false;
            cpu[i++] = fnv1a(span.data, span.bytes);
        }
        return true;
    }
};

// Use the same session and request pipe as the CPU fixture. Each view request
// holds a read. The producer can now turn the ring or unlink the view before
// "finish" lets the GPU access the pages. Only digests cross the pipe.
int cuda_session(const char* token, const char* file, int ordinal) {
    cudaStream_t stream = nullptr;
    int device = -1;
    if (cudaSetDevice(ordinal) != cudaSuccess || cudaGetDevice(&device) != cudaSuccess ||
        device != ordinal || cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess ||
        !prepare_digest()) return 1;
    std::string error;
    auto reader = open_stream_source(token, file, &error);
    if (!reader) return 1;
    std::vector<SourceView> views;
    std::map<uint64_t, uint64_t> last;
    std::deque<HeldRead> held;
    reader->heartbeat();
    std::cout << "ready " << getpid() << ' ' << device << std::endl;
    std::string name;
    while (std::getline(std::cin, name) && !name.empty()) {
        if (name == "finish") {
            if (held.empty() || !held.front().finish()) std::_Exit(1);
            const auto& done = held.front();
            std::cout << done.slot.key << ' ' << done.slot.snapshot.seq;
            for (size_t i = 0; i < 3; ++i) std::cout << ' ' << done.cpu[i] << ' ' << done.results[i][1];
            held.pop_front();  // release the claim before the producer checks
            std::cout << std::endl;
        } else if (name == "detach") {
            reader.reset();
            views.clear();
            last.clear();
            std::cout << "detached" << std::endl;
        } else if (name == "attach") {
            reader = open_stream_source(token, file, &error);
            std::cout << (reader ? "attached" : "refused") << std::endl;
        } else if (name == "alive") {
            reader->heartbeat();
            std::cout << reader->producer_alive() << std::endl;
        } else {
            reader->heartbeat();
            reader->sync(&views);
            std::optional<uint64_t> after;
            constexpr std::string_view prefix = "after ";
            if (name.rfind(prefix, 0) == 0) {
                const auto end = name.find(' ', prefix.size());
                after = std::stoull(name.substr(prefix.size(), end - prefix.size()));
                name.erase(0, end + 1);
            }
            const auto view = std::find_if(views.begin(), views.end(), [&](const auto& v) { return v.name == name; });
            if (view == views.end()) {
                std::cout << "missing" << std::endl;
                continue;
            }
            auto& next = held.emplace_back();
            next.work = reader->read_slot(view->key, after.value_or(last[view->key]), stream,
                [&](const StreamSlot& slot, void* queue) {
                    return slot.device == device && queue == stream && next.submit(slot, queue);
                });
            if (!next.work) {
                if (next.slot.key) std::_Exit(1);  // a launch or event failed
                held.pop_back();
                std::cout << "pending" << std::endl;
                continue;
            }
            if (next.work->poll() != ReadStatus::Pending) std::_Exit(1);
            const auto& slot = next.slot;
            const auto& snap = slot.snapshot;
            last[view->key] = snap.seq;
            void* context = nullptr;
            if (caliper_host::cudadrv::host_api().cuCtxGetCurrent(&context)) std::_Exit(1);
            std::cout << "held " << slot.key << ' ' << snap.seq << ' ' << snap.slot << ' '
                      << (uintptr_t)context << ' ' << (uintptr_t)snap.host_base << ' ' << slot.segment_bytes;
            for (auto span : {slot.payload, slot.aux, slot.stats})
                std::cout << ' ' << (uintptr_t)span.data << ' ' << span.bytes;
            std::cout << std::endl;
        }
    }
    if (!held.empty()) std::_Exit(1);
    return cudaStreamDestroy(stream) == cudaSuccess ? 0 : 1;
}
SessionState listed_state(const Session& test) {
    std::vector<SessionEntry> entries;
    REQUIRE(list_runs(test.root, &entries, nullptr));
    REQUIRE(entries.size() == 1);
    return session_state(entries[0]);
}

#endif

}  // namespace

TEST_CASE("live/posix: discovery, snapshots and claims across processes") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
    Session test;
    Producer child(test);
    child.expect_reply();
    CaliperLiveSessionInfo found{};
    found.struct_size = sizeof found;
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
    CHECK(found.pid == child.pid);
    CHECK(found.alive == 1);
    CHECK(found.view_count == 2);
    CHECK(found.compatible == 1);
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(found.start_unix_ms <= unix_ms());
    SessionFile record;
    REQUIRE(read_session_file(found.path, &record));
    CHECK(record.proc_start_us == proc_start_us(child.pid));
    CHECK(record.proc_start_us > 0);
    check_record(record);
    auto reader = open_reader(test, device.get());
    CHECK(reader->start_unix_ms() == found.start_unix_ms);
    check_reader(test, child);
    reader->heartbeat();
    // On macOS the list names the viewer only while its heartbeat is fresh. One ahead of the clock has the age 0,
    // thus the list can take any time.
    store_release(&MappedControl(test.token).ctl->viewer_heartbeat_ns, UINT64_MAX);
    REQUIRE(caliper_live_list_sessions_in(test.root.c_str(), &found, 1) == 1);
    CHECK(found.viewer_pid == getpid());
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    REQUIRE(views.size() == 2);
    const auto points_key = views.at(0).key;
    Snapshot series;
    REQUIRE(reader->take(views.at(1).key, 0, &series));
    CHECK(series.series_total == 4);
    const auto* series_header = static_cast<const CaliperLiveSegmentHeader*>(series.host_base);
    CHECK(load_seqcst(&series_header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);

    Snapshot first;
    REQUIRE(reader->take(points_key, 0, &first));
    CHECK(first.seq == 1);
    CHECK(first.stamp_ns > 0);
    CHECK(first.stamp_ns <= caliper_live_now_ns());
    CHECK(first.byte_offset % page_size() == 0);
    CHECK(first.aux_offset % 256 == 0);
    CHECK(*region(first.host_base, first.byte_offset) == 11);
    CHECK(*region(first.host_base, first.aux_offset) == 12);
    CHECK(first.stats[0] == 11);
    auto* header = static_cast<const CaliperLiveSegmentHeader*>(first.host_base);
    CHECK(load_seqcst(&header->viewer_reading_slot) == first.slot);

    reader->heartbeat();
    child.send('p');
    child.expect_reply();
    Snapshot next;
    REQUIRE(reader->take(points_key, first.seq, &next));
    CHECK(next.seq == 2);
    CHECK(*region(next.host_base, next.byte_offset) == 22);
    CHECK(load_seqcst(&header->viewer_prev_slot) == first.slot);
    CHECK(*region(first.host_base, first.byte_offset) == 11);
    reader->release_prev(points_key);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);

    child.send('r');
    child.expect_reply();
    CHECK_FALSE(shm_exists(seg_name(test.token, points_key)));
    CHECK(*region(next.host_base, next.byte_offset) == 22);
    REQUIRE(next.memory.handle);
    CHECK(next.memory.size == header->segment_bytes);
    CHECK(next.memory.read_only);
    CHECK(next.tensor().data == next.memory.handle);
    CHECK(next.auxiliary().data == next.memory.handle);
    sync_removed(*reader, &views, next);
    const auto replaced = std::find_if(views.begin(), views.end(), [](const auto& v) { return v.name == "points"; });
    REQUIRE(replaced != views.end());
    CHECK(replaced->key != points_key);
    Snapshot newest;
    REQUIRE(reader->take(replaced->key, 0, &newest));
    CHECK(newest.shape[0] == 3);
    CHECK(*region(newest.host_base, newest.byte_offset) == 33);

    reader.reset();
    child.send('q');
    CHECK(child.finish() == 0);
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
}

TEST_CASE("live/posix: owner death unlinks names and keeps a reader's mapping") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
    Session test;
    Producer child(test);
    child.expect_reply();
    auto reader = open_reader(test, device.get());
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    Snapshot held;
    REQUIRE(reader->take(views.at(0).key, 0, &held));
    const auto stale_pid = child.pid;
    REQUIRE(kill(stale_pid, SIGKILL) == 0);
    const int status = child.finish();
    REQUIRE(status >= 0);
    CHECK(WIFSIGNALED(status));
    CHECK_FALSE(reader->producer_alive());
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    CHECK_FALSE(shm_exists(seg_name(test.token, views.at(0).key)));
    CHECK(*region(held.host_base, held.byte_offset) == 11);

    auto replacement = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(replacement);
    auto d = points(2);
    REQUIRE(caliper_live_client_add_view(replacement.get(), &d));
    SessionFile stale;
    stale.pid = stale_pid;
    stale.protocol = CALIPER_LIVE_PROTOCOL_VERSION;
    stale.session = test.token;
    stale.segments = {ctl_name(test.token), seg_name(test.token, 1)};
    const auto path = sessions_dir(test.root) + "/" + std::to_string(stale_pid) + ".json";
    REQUIRE(write_session_file(path, stale, nullptr));
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 1);
    check_legacy_record(path);
    CHECK(shm_exists(ctl_name(test.token)));
    CHECK(shm_exists(seg_name(test.token, 1)));

    const auto replacement_path = std::string(caliper_live_client_session_file(replacement.get()));
    SessionFile reused;
    REQUIRE(read_session_file(replacement_path, &reused));
    ++reused.proc_start_us;
    --reused.start_unix_ms;
    const auto reused_path = sessions_dir(test.root) + "/reused.json";
    REQUIRE(write_session_file(reused_path, reused, nullptr));
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 1);
    CHECK_FALSE(std::filesystem::exists(reused_path));
    CHECK(shm_exists(ctl_name(test.token)));

    // The original client must leave a newer record at its old path alone.
    REQUIRE(write_session_file(replacement_path, reused, nullptr));
    check_replacement(replacement, d, replacement_path, reused);
    replacement.reset();
    CHECK(std::filesystem::exists(replacement_path));
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
}

TEST_CASE("live/posix: discovery retries incomplete cleanup and finishes without a control") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    const auto control = ctl_name(test.token);
    const auto view = seg_name(test.token, 1);
    REQUIRE(shm_unlink(control.c_str()) == 0);
    // Simulate a replacement with a different writer. It must survive the listing.
    const int fd = shm_open(view.c_str(), O_RDWR, 0);
    REQUIRE(fd >= 0);
    void* p = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    REQUIRE(p != MAP_FAILED);
    auto mapping = own_mapping(p, sizeof(CaliperLiveSegmentHeader));
    auto* h = static_cast<CaliperLiveSegmentHeader*>(p);
    const int32_t writer = h->writer_pid;
    h->writer_pid = getpid();
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK(std::filesystem::exists(path));
    CHECK(shm_exists(view));

    h->writer_pid = writer;
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK_FALSE(shm_exists(view));
    CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
}

TEST_CASE("live/posix: a name collision does not confer view ownership") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    // An empty object under the first view name. On Apple this is also what a
    // producer leaves when it dies between shm_open and ftruncate.
    const auto name = seg_name(test.token, 1);
    const int fd = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    REQUIRE(fd >= 0);
    auto d = points(2);
    auto* view = caliper_live_client_add_view(client.get(), &d);
    REQUIRE_MESSAGE(view, caliper_live_last_error());
    CHECK(info(view).segment_name == seg_name(test.token, 2));
    struct stat st{};
    REQUIRE(fstat(fd, &st) == 0);
    CHECK(st.st_size == 0);
    // Close removes the client's view and leaves the other object.
    client.reset();
    CHECK(shm_exists(name));
    CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
    CHECK_FALSE(shm_exists(ctl_name(test.token)));
    // The token stays usable while the other object exists.
    client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    REQUIRE(caliper_live_client_add_view(client.get(), &d));
    CHECK(shm_exists(name));
    CHECK(shm_unlink(name.c_str()) == 0);
    close(fd);
}

TEST_CASE("live/posix: close removes only its own write-only record") {
    Session test;
    REQUIRE(ensure_dir(sessions_dir(test.root)));
    const mode_t saved = umask(S_IRUSR);
    auto client = open_client(test.root.c_str(), test.token.c_str());
    umask(saved);
    REQUIRE(client);
    const std::string path = caliper_live_client_session_file(client.get());
    struct stat st{};
    REQUIRE(lstat(path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == S_IWUSR);
    client.reset();
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("live/posix: malformed ranges are rejected before a claim") {
    std::shared_ptr<void> device;
    if (!reader_device(device)) CALIPER_SKIP_NO_GPU("no Metal device for the live session reader");
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    auto d = points(2);
    auto* segment = caliper_live_client_add_view(client.get(), &d);
    REQUIRE(segment);
    REQUIRE(publish(segment, 7));
    auto* h = static_cast<CaliperLiveSegmentHeader*>(info(segment).host_ptr);
    const uint64_t stats_offset = h->stats_offset[0];
    const uint64_t payload_offset = h->slot_offset[0];
    const int fd = shm_open(ctl_name(test.token).c_str(), O_RDWR, 0);
    REQUIRE(fd >= 0);
    void* ctl = mmap(nullptr, (size_t)ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    REQUIRE(ctl != MAP_FAILED);
    auto control = own_mapping(ctl, (size_t)ctl_bytes());
    auto& row = static_cast<CaliperLiveControl*>(control.get())->views[0];
    SUBCASE("offset addition would wrap") { h->stats_offset[0] = UINT64_MAX - 255; }
    SUBCASE("stats overlap the payload") { h->stats_offset[0] = payload_offset; }
    SUBCASE("stats overlap another slot") { h->stats_offset[0] = h->slot_offset[1]; }
    SUBCASE("stats are not float aligned") { ++h->stats_offset[0]; }
    SUBCASE("payload is not page aligned") { h->slot_offset[0] += sizeof(float); }
    SUBCASE("shape multiplication would wrap") {
        // 4 * N * 3 wraps to the original 24 bytes if overflow goes unchecked.
        row.shape[0] = (INT64_C(1) << 62) + 2;
        row.aux_count = 0;
    }
    {
        auto reader = open_reader(test, device.get());
        std::vector<SourceView> views;
        REQUIRE(reader->sync(&views));
        CHECK(views.empty());
        CHECK(load_seqcst(&h->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    }
    row.shape[0] = d.shape[0];
    row.aux_count = d.aux_count;
    h->slot_offset[0] = payload_offset;
    // A v2 writer can place the arrays one float past the usual padding.
    CHECK(stats_offset % 256 == 0);
    h->stats_offset[0] = stats_offset + sizeof(float);
    h->aux_offset[0] += sizeof(float);
    std::fill_n(region(h, h->stats_offset[0]), 2, 7.0f);
    std::fill_n(region(h, h->aux_offset[0]), d.aux_count, 8.0f);
    auto reader = open_reader(test, device.get());
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    REQUIRE(views.size() == 1);
    Snapshot snapshot;
    REQUIRE(reader->take(views.front().key, 0, &snapshot));
    CHECK(*region(snapshot.host_base, snapshot.byte_offset) == 7);
    CHECK(snapshot.aux_offset == h->aux_offset[0]);
    CHECK(region(snapshot.host_base, snapshot.aux_offset)[1] == 8);
    CHECK(snapshot.stats == region(snapshot.host_base, h->stats_offset[0]));
    CHECK(snapshot.stats[1] == 7);
}

#ifdef CALIPER_TEST_LIVE_CUDA
TEST_CASE("live/posix: a pending CUDA read keeps its claim and the reader lock after its source goes") {
    int ordinal = -1;
    if (cudaSetDevice(0) != cudaSuccess || cudaGetDevice(&ordinal) != cudaSuccess)
        CALIPER_SKIP_NO_GPU("no CUDA device for the reader");
    if (!caliper_host::cudadrv::query_device(ordinal).ats_access)
        CALIPER_SKIP_NO_GPU("the CUDA device lacks both pageable memory attributes");
    cudaStream_t stream = nullptr;
    REQUIRE(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess);
    struct StreamOwner {
        cudaStream_t stream;
        ~StreamOwner() { cudaStreamDestroy(stream); }
    } own{stream};
    REQUIRE(prepare_digest());

    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    std::string error;
    auto reader = open_stream_source(test.token, path, &error);
    REQUIRE_MESSAGE(reader, error);
    std::vector<SourceView> views;
    REQUIRE(reader->sync(&views));
    REQUIRE(views.size() == 2);
    const uint64_t key = views.at(0).key;
    // A mapping of the view header of its own outlives every reader mapping.
    const int fd = shm_open(seg_name(test.token, key).c_str(), O_RDONLY, 0);
    REQUIRE(fd >= 0);
    void* base = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    REQUIRE(base != MAP_FAILED);
    auto view = own_mapping(base, sizeof(CaliperLiveSegmentHeader));
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(base);
    auto claims = [&] {
        return std::make_pair(load_seqcst(&header->viewer_reading_slot), load_seqcst(&header->viewer_prev_slot));
    };

    auto held = std::make_unique<HeldRead>();
    held->work = reader->read_slot(key, 0, stream, [&](const StreamSlot& slot, void* queue) {
        return slot.device == ordinal && held->submit(slot, queue);
    });
    REQUIRE(held->work);
    REQUIRE(held->work->poll() == ReadStatus::Pending);
    const auto claimed = std::make_pair(held->slot.snapshot.slot, CALIPER_LIVE_SLOT_NONE);
    CHECK(claims() == claimed);
    // The producer turns the ring around the claimed slot.
    for (int i = 0; i < 2; ++i) {
        reader->heartbeat();
        child.send('p');
        child.expect_reply();
    }
    CHECK(load_seqcst(&header->published_slot) != claimed.first);
    CHECK(claims() == claimed);

    // The source goes first. The read keeps its claim and the reader lock, so
    // no reader in this or another process is admitted and clears the claim.
    reader.reset();
    CHECK(claims() == claimed);
    CHECK(listed_state(test) == SessionState::Viewed);
    child.send('v');
    child.expect_reply();
    CHECK_FALSE(open_shm_source(test.token, nullptr, &error, nullptr));
    CHECK(error.find("one viewer per session") != std::string::npos);
    CHECK(claims() == claimed);

    // The kernels read the slot only now. They see the claimed snapshot.
    REQUIRE(held->finish());
    const std::vector<float> payload(6, 11.0f), labels(2, 12.0f), stats(2, 11.0f);
    size_t i = 0;
    for (const auto* values : {&payload, &labels, &stats}) {
        const uint64_t expected = fnv1a(values->data(), values->size() * sizeof(float));
        CHECK(held->cpu[i] == expected);
        CHECK(held->results[i][1] == expected);
        ++i;
    }
    // Completion alone does not end the claim. The end of the read does.
    CHECK(claims() == claimed);
    CHECK(listed_state(test) == SessionState::Viewed);
    held.reset();
    CHECK(claims() == std::make_pair(CALIPER_LIVE_SLOT_NONE, CALIPER_LIVE_SLOT_NONE));
    CHECK(listed_state(test) == SessionState::Running);
    CHECK(open_shm_source(test.token, nullptr, &error, nullptr));
    child.send('q');
    CHECK(child.finish() == 0);
}
#endif

int run_cuda_reader(const char* token, const char* file, const char* ordinal) {
#ifdef CALIPER_TEST_LIVE_CUDA
    return cuda_session(token, file, std::stoi(ordinal));
#else
    return caliper_test::require_gpu() ? 1 : caliper_test::kSkipExitCode;
#endif
}

REGISTER_LISTENER("caliper_case_counter", 0, caliper_test::CaseCounter);
int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 4 && std::strcmp(argv[1], "--produce") == 0) return producer(argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--reclaim") == 0) {
        // For a run in another PID namespace: list, then try to take the token.
        const int listed = caliper_live_list_sessions_in(argv[2], nullptr, 0);
        const bool opened = (bool)open_client(argv[2], argv[3]);
        std::printf("listed=%d opened=%d control=%d view=%d\n", listed, (int)opened,
                    (int)shm_exists(ctl_name(argv[3])), (int)shm_exists(seg_name(argv[3], 1)));
        return 0;
    }
    if (auto result = extra_command(argc, argv)) return *result;
    test_program = argv[0];
    doctest::Context context(argc, argv);
    const int result = context.run();
    return context.shouldExit() ? result : caliper_test::finish(result);
}
