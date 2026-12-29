// Renew the program epoch on attachment and keep the latest unread answers.
#include "runtime/live/live_net_program_mailbox.h"

#include <utility>

namespace caliper_live {

void NetProgramMailbox::attach(const std::string& session) {
    if (program_fresh_ || program_session_ != session) {
        program_epoch_ = ++program_epochs_;
        program_fresh_ = false;
        program_session_ = session;
    }
}

void NetProgramMailbox::push(ProgramAnswer&& answer) {
    if (program_answers_.size() >= kMaxProgramAnswers) program_answers_.pop_front();
    program_answers_.push_back(std::move(answer));
}

std::vector<ProgramAnswer> NetProgramMailbox::take() {
    std::vector<ProgramAnswer> out(program_answers_.begin(), program_answers_.end());
    program_answers_.clear();
    return out;
}

}  // namespace caliper_live
