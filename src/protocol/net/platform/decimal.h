#pragma once

namespace caliper_net {
// Parse a JSON decimal in the C locale, even if the host changed LC_NUMERIC.
// As in strtod, end receives the address of the first unused character.
double strtod_c(const char* text, char** end);
}
