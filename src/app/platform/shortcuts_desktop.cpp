#include "app/platform/shortcuts.h"

namespace caliper_host::shortcuts {
// No File menu binds the function keys on these hosts.
const char* const kOpenProjectKey = "";
const char* const kAttachSessionKey = "";
const char* const kLivePageKey = "";
const KeyCap kKeyCommand = {"Ctrl K", "Ctrl K", 0};
const KeyCap kKeyAgent   = {"Ctrl ,", "Ctrl ,", 0};
const char* const kNewInstrumentKey = "";
const char* const kFindKey = "Ctrl F";

std::string chord(const char* key, bool shift) {
    return std::string(shift ? "Shift " : "") + "Ctrl " + key;
}
}
