// The test thread requests a memory report at a GPU context refusal. No state persists.
// Other errors get no extra text. Missing readings leave the original failure intact.
#pragma once

#include <string>
#include <string_view>

namespace caliper_test {
std::string gpu_context_details(std::string_view reason);
}
