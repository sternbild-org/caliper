#pragma once

#include <cstdint>
#include <functional>
#include <string>

struct GLFWwindow;
struct CaliperCore;

namespace caliper_host {
using PressCallback = void (*)(GLFWwindow*, int, int, int);
void install_press_callback(GLFWwindow* window, PressCallback callback);

using FolderNotice = std::function<void(const std::string&)>;
FolderNotice folder_reveal(bool hidden, FolderNotice notice);

// Frame input and the renderer trace share the same time base. A negative
// CPU time means the kernel could not supply an accounting record.
const char* pen_trace_directory();
std::int64_t process_cpu_us();

// Return zero on success. On a failure the caller returns this command exit code.
int read_stream_link(std::string& url);
std::string stream_display_text(CaliperCore*, const std::string& text, const std::string& fallback);
bool supports_live_interpretation(CaliperCore*);
std::string session_link(const std::string& url, const std::string& session);
}
