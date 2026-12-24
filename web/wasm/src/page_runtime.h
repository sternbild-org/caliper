// page_runtime.h: the instrument page of Caliper Web (caliperConfig.feed "session"). The app's own
// BlueprintRuntime (src/runtime/blueprint_runtime) draws the instrument that is open in the app, over the
// whole canvas, from the snapshots of the app's session that the page applies (the command
// page.snapshot). The page draws nothing of its own in the instrument's area.
#pragma once

#include <string>

struct CaliperCore;

namespace caliper_web {

// Starts the page without a blueprint, for the saved instrument `instrument` that the page's address
// names (empty: the one open in the app); its scenes draw on the hosted core's renderer. `person`: the
// page is the person's own window, whose host takes the commands of the run's controls (Module.
// onPageCommand) and gives back each answer with page_runtime_reply().
void page_runtime_start(CaliperCore* core, const std::string& instrument, bool person);
bool page_runtime_active();
bool page_runtime_feed_audio(const char* audio_json);
// The arguments of the next page.snapshot, as JSON text.
std::string page_runtime_request();
// Applies one answer of page.snapshot (the command's envelope, as JSON text). False and `why` when it
// is refused or does not decode; the page then keeps the last snapshot it applied.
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
// The page's facts for Module.caliperStats.page, as JSON.
std::string page_runtime_stats();
void page_runtime_stop();

}  // namespace caliper_web
