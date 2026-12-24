// page_runtime.h: the instrument page of Caliper Web (caliperConfig.feed "session"). The app's own
// BlueprintRuntime (src/runtime/blueprint_runtime) draws the instrument that this window shows, over the
// whole canvas, from the snapshots of the app's session that the page applies (the command
// page.snapshot). The page draws nothing of its own in the instrument's area.
#pragma once

#include <string>

struct CaliperCore;

namespace caliper_web {

// Starts the page without a blueprint, for the saved instrument `instrument` that the page's address
// names; its scenes draw on the hosted core's renderer. `window` is the name of a window of the person in
// page.snapshot, empty for a viewer link. A window of the person has the tabs of the project. It gives its
// host each instrument that it selects (Module.onPageSelect), and without `instrument` it selects one from
// the first answers. Its host also takes the commands of the controls (Module.onPageCommand) and gives back
// each answer with page_runtime_reply().
void page_runtime_start(CaliperCore* core, const std::string& instrument, const std::string& window);
bool page_runtime_active();
bool page_runtime_feed_audio(const char* audio_json);
// The arguments of the next page.snapshot, as JSON text.
std::string page_runtime_request();
// Applies one answer of page.snapshot (the command's envelope, as JSON text). False when the page keeps the
// last snapshot that it applied: `why` says why the answer was refused or did not decode, and it is empty
// when the page waits for a later answer.
bool page_runtime_apply(const std::string& envelope_json, std::string* why);
// Draws the page into the whole canvas inside the current ImGui frame.
void page_runtime_draw();
// The answer of the command that the page gave its host as `ticket`: the command's envelope as JSON
// text, which the control that sent it shows as the app window shows its own. Empty when the
// command did not reach the app: the page's disconnect banner then tells it, and no notice does.
// `completed` is the number that the app gave the command (CommandResult::completed), or 0. The page keeps what
// the command asked for until a snapshot includes that number.
void page_runtime_reply(int ticket, const std::string& envelope_json, std::uint64_t completed);
// Publish the state of the draw that reached the canvas queue.
bool page_runtime_submitted();
// The page has the tabs of the project, which stay above the cover of an instrument that loads.
bool page_runtime_has_tabs();
// The page's facts for Module.caliperStats.page, as JSON.
std::string page_runtime_stats();
void page_runtime_stop();

}  // namespace caliper_web
