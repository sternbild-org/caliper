// The menu owns each shortcut. These immutable captions also supply
// the ASCII fallback when the active font lacks the Command symbol.
#include "app/platform/shortcuts.h"
#include "app/platform/desktop_menu_items.h"

namespace caliper_host::shortcuts {
namespace {
using desktop_menu::Action;
using desktop_menu::primary_caption;
constexpr auto command = primary_caption<Action::command>("⌘");
constexpr auto command_ascii = primary_caption<Action::command>("Cmd ");
constexpr auto settings = primary_caption<Action::settings>("⌘");
constexpr auto settings_ascii = primary_caption<Action::settings>("Cmd ");
constexpr auto find_key = primary_caption<Action::find>("⌘");
}  // namespace

const char* const kOpenProjectKey = desktop_menu::open_workspace.label;
const char* const kAttachSessionKey = desktop_menu::attach_run.label;
const char* const kLivePageKey = desktop_menu::live_page.label;
const KeyCap kKeyCommand = {command.data(), command_ascii.data(), 0x2318};  // U+2318 COMMAND KEY
const KeyCap kKeyAgent = {settings.data(), settings_ascii.data(), 0x2318};
const char* const kNewInstrumentKey = desktop_menu::new_instrument.label;
const char* const kFindKey = find_key.data();

std::string chord(const char* key, bool shift) {
    return std::string(shift ? "\xE2\x87\xA7" : "") + "\xE2\x8C\x98" + key;
}
}
