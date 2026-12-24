#include "app/platform/desktop.h"
#include "app/platform/folder_picker.h"
#include "cli/cli.h"
#include "protocol/env_gen.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"

#include <GLFW/glfw3.h>
#include <sys/resource.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>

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

std::string stream_display_text(CaliperCore* core, const std::string& text, const std::string& fallback) {
    if (auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core)))
        return net->display_text(text, fallback);
    return text.empty() ? fallback : text;
}

std::string session_link(const std::string& url, const std::string& session) {
    caliper_live::StreamUrl link;
    std::string why;
    if (!caliper_live::parse_stream_url(url, &link, &why)) return {};
    return link.ws_url + "&session=" + session;
}

int read_stream_link(std::string& url) {
    if (caliper_host::input_is_terminal()) {
        std::fputs("caliper: --url - needs a pipe or redirected stdin\n", stderr);
        return 2;
    }
    const auto invalid_link = [] {
        std::fputs("caliper: --url - needs a valid stream link on stdin\n", stderr);
        return 2;
    };
    std::string line;
    if (!std::getline(std::cin, line)) return invalid_link();
    const auto first = line.find_first_not_of(" \t");
    const auto last = line.find_last_not_of(" \t\r");
    if (last == std::string::npos || first > last ||
        std::any_of(line.begin() + first, line.begin() + last + 1,
                    [](unsigned char c) { return c < ' ' || c > '~'; }))
        return invalid_link();
    caliper_live::StreamUrl link;
    std::string error;
    // The validator can quote parts of invalid input. Keep its error private.
    if (!caliper_live::parse_stream_url(line, &link, &error)) return invalid_link();
    // Use the canonical URL so attach logs only a validated endpoint.
    url = std::move(link.ws_url);
    if (!link.session.empty()) url += "&session=" + link.session;
    return 0;
}
}  // namespace caliper_host
