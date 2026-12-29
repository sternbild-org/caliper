// Keep program state and replies for the frame across stream attachments.
// The network source checks capabilities and sends the program requests.
#pragma once

#include "runtime/live/live_net_source.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace caliper_live {

// The source mutex guards the mailbox on the network and frame threads.
// All streams share an atomic counter. A switch to another stream renews
// the epoch even when both streams have the same local attachment count.
class NetProgramMailbox {
public:
    void set_available(bool available) { server_programs_ = available; }
    bool available() const { return server_programs_; }
    void renew_on_attach() { program_fresh_ = true; }
    uint64_t epoch() const { return program_epoch_; }

    void attach(const std::string& session);
    void push(ProgramAnswer&& answer);
    std::vector<ProgramAnswer> take();

private:
    static constexpr size_t kMaxProgramAnswers = 64;   // answers the frame thread has not read
    inline static std::atomic<uint64_t> program_epochs_{0};
    bool server_programs_ = false;
    bool program_fresh_ = false;
    uint64_t program_epoch_ = 0;
    std::string program_session_;
    std::deque<ProgramAnswer> program_answers_;
};

}  // namespace caliper_live
