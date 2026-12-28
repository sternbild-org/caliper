#pragma once
// A viewer of a local run for the tests. Each wait ends with an answer of the
// producer or with the end of its connection. POSIX only.
#include "compute/live/live_shm.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>

namespace caliper_test {

inline void wait_for_producer(int connection) {
    pollfd event{connection, POLLIN, 0};
    while (poll(&event, 1, -1) < 0 && errno == EINTR) {}
}

// Connect and wait until the producer admits or refuses this viewer.
inline std::unique_ptr<caliper_live::SessionConnection> connect(const std::string& root, const std::string& token,
                                                                std::string* error) {
    using Answer = caliper_live::SessionConnection::Answer;
    auto connection = caliper_live::SessionConnection::open(root, token, error);
    while (connection) {
        const Answer answer = connection->answer(error);
        if (answer == Answer::Admitted) return connection;
        if (answer == Answer::Refused) return {};
        wait_for_producer(connection->descriptor());
    }
    return {};
}

struct Viewer {
    std::shared_ptr<caliper_live::Source> source;
    std::vector<caliper_live::SourceView> views;
    caliper_live::SessionConnection* connection = nullptr;   // the source owns it

    explicit operator bool() const { return (bool)source; }
    caliper_live::Source* operator->() const { return source.get(); }
    void reset() { source.reset(); views.clear(); }

    // The view of this name after its segment arrived. Null when the session has no such
    // view, when the viewer refuses it, and when the producer went first.
    const caliper_live::SourceView* view(const std::string& name) {
        for (;;) {
            source->sync(&views);
            const auto it = std::find_if(views.begin(), views.end(), [&](const auto& v) { return v.name == name; });
            if (it != views.end()) return &*it;
            if (!connection->open_requests() || connection->ended()) return nullptr;
            wait_for_producer(connection->descriptor());
        }
    }
};

// `device` is the renderer's device, which macOS needs. `open` makes the source.
template <typename Open>
Viewer attach(const std::string& root, const std::string& token, std::string* error, Open&& open) {
    Viewer viewer;
    auto connection = connect(root, token, error);
    if (!connection) return viewer;
    viewer.connection = connection.get();
    viewer.source = open(std::move(connection), error);
    return viewer;
}
inline Viewer attach(const std::string& root, const std::string& token, void* device, std::string* error) {
    return attach(root, token, error, [&](auto connection, std::string* why) {
        return caliper_live::open_shm_source(std::move(connection), device, why);
    });
}

// The memory of a session, read without a device.
struct SessionMemory {
    std::unique_ptr<caliper_live::SessionConnection> connection;
    std::shared_ptr<const CaliperLiveControl> control;

    explicit operator bool() const { return (bool)control; }

    static std::shared_ptr<const void> map(int file) {
        struct stat st{};
        if (fstat(file, &st) != 0) return {};
        const size_t size = (size_t)st.st_size;
        void* p = mmap(nullptr, size, PROT_READ, MAP_SHARED, file, 0);
        if (p == MAP_FAILED) return {};
        return std::shared_ptr<const void>(p, [size](const void* at) { munmap(const_cast<void*>(at), size); });
    }
    const CaliperLiveViewEntry* entry(const char* name) const {
        for (const auto& e : control->views)
            if (caliper_live::load_acquire(&e.state) == CALIPER_LIVE_ENTRY_ACTIVE && !std::strcmp(e.name, name))
                return &e;
        return nullptr;
    }
    // The segment of a row. Null when the producer no longer has it.
    std::shared_ptr<const void> segment(const CaliperLiveViewEntry& row) {
        std::shared_ptr<const void> memory;
        connection->request(row.view_id);
        while (connection->open_requests() && !connection->ended()) {
            wait_for_producer(connection->descriptor());
            connection->receive([&](uint64_t, int file, const std::string&) { if (file >= 0) memory = map(file); });
        }
        return memory;
    }
};
inline SessionMemory read_session(const std::string& root, const std::string& token, std::string* error) {
    SessionMemory memory;
    memory.connection = connect(root, token, error);
    if (memory.connection)
        memory.control = std::static_pointer_cast<const CaliperLiveControl>(
            SessionMemory::map(memory.connection->control()));
    return memory;
}

}  // namespace caliper_test
