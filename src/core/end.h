#pragma once
// caliper_builder::End: the one statement that a thing ended.
//
// Each job, run, connection and session has one owner. The owner ends the
// thing one time, with an End that names the reason. Each other side waits
// for that statement and never concludes an end from silence, because a lost
// connection and a finished run need different reactions
// (docs/development/code-conventions.md, State Changes and Threads).
//
// A function that ends a thing takes an End with no default value, thus each
// call site names the reason. registry/events.toml holds the list of reasons
// and their meanings.
#include "core/events_gen.h"

#include <string>
#include <utility>

namespace caliper_builder {

inline const char* end_reason_name(EndReason reason) { return kEndReasons[static_cast<unsigned>(reason)]; }

struct End {
    EndReason reason;
    // One plain sentence for a person. It says who ended the thing.
    std::string message;

    End(EndReason r, std::string m) : reason(r), message(std::move(m)) {}
};

}  // namespace caliper_builder
