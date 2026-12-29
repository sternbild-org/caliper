#pragma once
// ============================================================================
// snapshot_encoder.h: the writer of deferred command results (caliper_builder::DeferredResult), which
// page.snapshot and capture.frame give to the transport. One thread writes page JSON and encodes
// captured pixels.
//
// Each request owns its answer. The writer takes the requests in the order in which their commands
// answered, and it writes the result of a request only for that request: two requests of one browser
// session can name different instruments, steps or known versions, and each capture belongs to one
// barrier. A request that goes away before its turn leaves the line and is not written. Thus the line
// is never longer than the API server's commands held at once (ApiServer::Options::max_commands).
//
// THREADS. pending() and the PendingCommand's ready() and envelope() may run on any thread and never
// wait for a write. The writer's thread touches only the result objects it was handed, never the
// session. shutdown() stops the thread after the write that runs, joins it, and answers every request
// that still waits with command.shutdown; the destructor calls it. A PendingCommand stays valid after
// the writer is gone.
// ============================================================================
#include "app/api/command_gateway.h"

#include <core/commands/command.h>

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>

namespace caliper_api {

inline constexpr char kCommandShutdownText[] = "The command layer went away before this completed.";

class SnapshotEncoder {
public:
    SnapshotEncoder();
    ~SnapshotEncoder();
    SnapshotEncoder(const SnapshotEncoder&) = delete;
    SnapshotEncoder& operator=(const SnapshotEncoder&) = delete;

    // The PendingCommand of one command over the queue's future: ready once the command layer has
    // answered and, for a deferred result, once the writer has written its text.
    std::unique_ptr<PendingCommand> pending(std::future<caliper_builder::CommandResult> result);
    void shutdown();

    // For tests: the requests in the line, the writes done, and whether the thread runs.
    std::size_t waiting() const;
    std::uint64_t writes() const;
    bool running() const;

    struct State;

private:
    std::shared_ptr<State> state_;
};

}  // namespace caliper_api
