// The attached script of a program host (runtime/live/live_programs.h) in a test.
#pragma once
#include "runtime/live/live_programs.h"

#include <string>
#include <utility>
#include <vector>

// Shows one instrument, as the app window does without a browser window.
inline void show_instrument(caliper_live::AppProgramHost& host, const caliper_builder::blueprint::Blueprint& blueprint) {
    host.show({{std::string(), std::string(), blueprint, nullptr}});
}

// A ProgramLink that records each PROGRAM and hands back the answers a case queues.
struct RecordingProgramLink final : caliper_live::ProgramLink {
    std::vector<caliper_net::wire::Program> sent;
    std::vector<caliper_live::ProgramAnswer> answers;
    uint32_t next = 1;
    bool attached = true;
    bool ready() override { return attached; }
    uint64_t epoch() override { return 1; }
    uint32_t send(caliper_net::wire::Program m) override {
        m.request_id = next++;
        sent.push_back(std::move(m));
        return sent.back().request_id;
    }
    std::vector<caliper_live::ProgramAnswer> take() override {
        std::vector<caliper_live::ProgramAnswer> out;
        out.swap(answers);
        return out;
    }
    std::vector<caliper_net::wire::Program> of(const std::string& op, const std::string& id) const {
        std::vector<caliper_net::wire::Program> out;
        for (const auto& m : sent)
            if (m.op == op && m.id == id) out.push_back(m);
        return out;
    }
};
