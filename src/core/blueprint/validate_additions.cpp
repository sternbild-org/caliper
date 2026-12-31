// The shared helper of the validator's entry points for the keys of
// design/instrument-interface.md (validate_additions.h).
#include "core/blueprint/validate_additions.h"
#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::blueprint::detail {

std::string invalid_range(const std::string& path) {
    return path + ".min must be below " + path + ".max.";
}

void not_built(Sink& sink, const std::string& what, const std::string& path) {
    sink.error(caliper_codes::kBlueprintNotBuilt, "Caliper reads " + what + " but does not build it yet.", path);
}

}  // namespace caliper_builder::blueprint::detail
