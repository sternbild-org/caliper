// This interface supplies keyboard shortcut labels and formats chords for display.
// The labels are constants. A `KeyCap` pairs a symbol with an ASCII fallback.
// `chord` runs on the caller's thread and returns a string that the caller owns.
#pragma once
#include <imgui.h>
#include <string>

namespace caliper_host::shortcuts {
struct KeyCap {
    const char* symbol;   // UTF-8
    const char* ascii;
    ImWchar probe;        // codepoint of `symbol` to test; 0 = plain ASCII
};
extern const char* const kOpenProjectKey;
extern const char* const kAttachSessionKey;
extern const char* const kLivePageKey;
extern const char* const kNewInstrumentKey;
extern const char* const kFindKey;
extern const KeyCap kKeyCommand;
extern const KeyCap kKeyAgent;
std::string chord(const char* key, bool shift = false);
}
