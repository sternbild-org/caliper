// Static captions for the frame thread. The Linux menu does not yet
// bind function keys, so the corresponding actions keep empty captions.
#include "app/platform/shortcuts.h"
#include "app/platform/desktop_menu_items.h"

namespace caliper_host::shortcuts {
namespace {
using desktop_menu::Action;
using desktop_menu::primary_caption;
constexpr auto command = primary_caption<Action::command>("Ctrl ");
constexpr auto settings = primary_caption<Action::settings>("Ctrl ");
constexpr auto find_key = primary_caption<Action::find>("Ctrl ");
}  // namespace

const char* const kOpenProjectKey = "";
const char* const kAttachSessionKey = "";
const char* const kLivePageKey = "";
const KeyCap kKeyCommand = {command.data(), command.data(), 0};
const KeyCap kKeyAgent = {settings.data(), settings.data(), 0};
const char* const kNewInstrumentKey = "";
const char* const kFindKey = find_key.data();

std::string chord(const char* key, bool shift) {
    return std::string(shift ? "Shift " : "") + "Ctrl " + key;
}
}
