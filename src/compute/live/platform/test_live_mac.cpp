#include "compute/live/tests/live_fixture.h"
#include "compute/device/device_adapter.h"
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>

namespace live_test {

char** spawn_environment() { return *_NSGetEnviron(); }

bool reader_device(std::shared_ptr<void>& device) {
    if (!caliper_test::force_no_gpu()) device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).native_device(nullptr, nullptr).handle;
    return static_cast<bool>(device);
}

// The PID and heartbeat fixture needs no lock or namespace probes.
bool prepare_producer() { return true; }
int producer_command(char, char&, Client&, const char*) { return 0; }
std::optional<int> extra_command(int, char**) { return std::nullopt; }
void check_record(const SessionFile&) {}
void check_reader(const Session&, Producer&) {}
void check_replacement(Client&, CaliperLiveViewDesc&, const std::string&, const SessionFile&) {}

void sync_removed(Source& reader, std::vector<SourceView>* views, const Snapshot& next) {
    CHECK(next.device == CALIPER_DEV_METAL);
    CHECK(next.memory.kind == caliper::device::ExternalKind::NativeBuffer);
    std::unique_ptr<const void, decltype(&CFRelease)> keep(CFRetain(next.memory.handle), CFRelease);
    REQUIRE(reader.sync(views));
    CHECK(*region(next.host_base, next.byte_offset) == 22);
}

void check_legacy_record(const std::string& path) { CHECK_FALSE(std::filesystem::exists(path)); }

}  // namespace live_test
using namespace live_test;
TEST_CASE("live/posix: a dead control of another protocol version is reclaimed on Apple") {
    Session test;
    Producer child(test);
    child.expect_reply();
    const auto path = published_record(test);
    // Give the control and both views the other version, as its client writes them.
    for (const auto& name : {ctl_name(test.token), seg_name(test.token, 1), seg_name(test.token, 2)}) {
        const int fd = shm_open(name.c_str(), O_RDWR, 0);
        REQUIRE(fd >= 0);
        void* p = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        REQUIRE(p != MAP_FAILED);
        // The version follows the magic in the control and in the view header.
        static_assert(offsetof(CaliperLiveControl, version) == offsetof(CaliperLiveSegmentHeader, version));
        static_cast<CaliperLiveSegmentHeader*>(p)->version = CALIPER_LIVE_PROTOCOL_VERSION + 1;
        munmap(p, sizeof(CaliperLiveSegmentHeader));
    }
    SessionFile record;
    REQUIRE(read_session_file(path, &record));
    ++record.protocol;
    REQUIRE(write_session_file(path, record, nullptr));
    // The producer runs: its control and record stay.
    CHECK_FALSE(open_client(test.root.c_str(), test.token.c_str()));
    CHECK(shm_exists(ctl_name(test.token)));
    REQUIRE(kill(child.pid, SIGKILL) == 0);
    REQUIRE(child.finish() >= 0);
    SUBCASE("the session list reclaims it through its record") {
        CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
        CHECK_FALSE(std::filesystem::exists(path));
        CHECK_FALSE(shm_exists(ctl_name(test.token)));
        CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
        CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
        CHECK(open_client(test.root.c_str(), test.token.c_str()));
    }
    SUBCASE("a client open of the token reclaims it through its table") {
        auto next = open_client(test.root.c_str(), test.token.c_str());
        REQUIRE_MESSAGE(next, caliper_live_last_error());
        CHECK_FALSE(shm_exists(seg_name(test.token, 1)));
        CHECK_FALSE(shm_exists(seg_name(test.token, 2)));
    }
}
TEST_CASE("live/posix: a stale record leaves a live Apple control of another version") {
    Session test;
    auto client = open_client(test.root.c_str(), test.token.c_str());
    REQUIRE(client);
    const std::string path = caliper_live_client_session_file(client.get());
    const int fd = shm_open(ctl_name(test.token).c_str(), O_RDWR, 0);
    REQUIRE(fd >= 0);
    void* base = mmap(nullptr, ctl_bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    REQUIRE(base != MAP_FAILED);
    auto mapping = own_mapping(base, ctl_bytes());
    auto* ctl = static_cast<CaliperLiveControl*>(mapping.get());

    SessionFile record;
    REQUIRE(read_session_file(path, &record));
    ++ctl->version;
    record.protocol = (int32_t)ctl->version;
    record.proc_start_us = 1;   // PID now belongs to the live session
    record.start_unix_ms -= 1;
    REQUIRE(write_session_file(path, record, nullptr));
    CHECK(caliper_live_list_sessions_in(test.root.c_str(), nullptr, 0) == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    CHECK(shm_exists(ctl_name(test.token)));
}
