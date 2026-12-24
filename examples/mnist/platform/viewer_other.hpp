#pragma once
// Only the shared-memory hosts reach the viewer wait.
namespace mnist {
struct LocalViewer {
    LocalViewer(caliper::Session&, bool, const char*) {
        std::cout << "Waiting for a local reader (pid " << caliper::detail::sender_pid() << ")" << std::endl;
    }
    void poll() {}
    const char* timeout_notice() const { return "Local reader did not attach within "; }
};
}
