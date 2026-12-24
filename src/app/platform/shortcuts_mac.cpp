#include "app/platform/shortcuts.h"

namespace caliper_host::shortcuts {
// The native File menu registers F2 through F5.
const char* const kOpenProjectKey = "F2";
const char* const kAttachSessionKey = "F4";
const char* const kLivePageKey = "F5";
const KeyCap kKeyCommand = {"\xe2\x8c\x98K", "Cmd K", 0x2318};             // ⌘K
const KeyCap kKeyAgent   = {"\xe2\x8c\x98,", "Cmd ,", 0x2318};             // ⌘,
const char* const kNewInstrumentKey = "F3";
const char* const kFindKey = "⌘" "F";

std::string chord(const char* key, bool shift) {
    return std::string(shift ? "\xE2\x87\xA7" : "") + "\xE2\x8C\x98" + key;
}
}
