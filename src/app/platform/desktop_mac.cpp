#include "app/platform/desktop.h"
#include "app/platform/folder_picker.h"
#include "protocol/env_gen.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"

#include <GLFW/glfw3.h>
#include <sys/resource.h>
#include <cstdlib>

namespace caliper_host {
// Cocoa sends a press without its position. Record the position before
// the next motion event can change the cursor seen by the frame.
void install_press_callback(GLFWwindow* window, PressCallback callback) {
    glfwSetMouseButtonCallback(window, callback);
}

FolderNotice folder_reveal(bool hidden, FolderNotice notice) {
    return [hidden, notice = std::move(notice)](const std::string& folder) {
        notice(folder);
        if (!hidden) reveal_in_finder(folder);
    };
}

const char* pen_trace_directory() { return std::getenv(caliper_env::kTestBlueprintUiShots); }

std::int64_t process_cpu_us() {
    struct rusage cpu{};
    if (getrusage(RUSAGE_SELF, &cpu) != 0) return -1;
    // timeval stores whole seconds and residual microseconds.
    return (cpu.ru_utime.tv_sec + cpu.ru_stime.tv_sec) * 1000000LL +
           cpu.ru_utime.tv_usec + cpu.ru_stime.tv_usec;
}

bool supports_live_interpretation(CaliperCore* core) {
    auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    return net && net->programs_ready(nullptr) && net->supports_interpretation();
}

std::string session_link(const std::string& url, const std::string& session) {
    caliper_live::StreamUrl link;
    std::string why;
    if (!caliper_live::parse_stream_url(url, &link, &why)) return {};
    return link.ws_url + "&session=" + session;
}
}  // namespace caliper_host
