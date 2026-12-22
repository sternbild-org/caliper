// Native hosts register the runtime provider before any session starts.
// The provider outlives every call from a session or a blueprint validator.
#include "runtime/interface_engine/luau_checks.h"

namespace {

struct SessionChecks {
    SessionChecks() { caliper_builder::register_luau_checks(caliper_ui::luau_checks()); }
} session_checks;

}  // namespace
