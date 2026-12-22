// Opening a link of the browser viewer in the default browser (open_url.h).
#include "app/platform/open_url.h"

#include "app/api/app_api.h"
#include "core/jobs/background_tasks.h"

#include <cerrno>
#include <cstring>
#include <string>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#endif
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace caliper_host {

#ifndef _WIN32
bool spawn_detached(const std::vector<std::string>& args, std::string* why) {
    if (args.empty()) {
        if (why) *why = "nothing to start";
        return false;
    }
    std::vector<std::string> copy = args;
    std::vector<char*> argv;
    for (auto& a : copy) argv.push_back(a.data());
    argv.push_back(nullptr);
    // Only the standard descriptors reach the child, each on /dev/null, so
    // that no descriptor of the app (a listening socket, a pipe) passes to
    // it or to a browser it starts, and nothing it prints lands in the app's
    // output; the signal mask and dispositions are the defaults, and it
    // leads a process group of its own.
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP;
#if defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;   // every descriptor not acted on above is closed
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
    posix_spawnattr_setflags(&attr, flags);
    posix_spawnattr_setpgroup(&attr, 0);
    sigset_t empty_set;
    sigemptyset(&empty_set);
    posix_spawnattr_setsigmask(&attr, &empty_set);
    sigset_t defaults;
    sigemptyset(&defaults);
    for (int sig : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD}) sigaddset(&defaults, sig);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    pid_t pid = 0;
#ifdef __APPLE__
    const int rc = posix_spawn(&pid, argv[0], &actions, &attr, argv.data(), environ);
#else
    const int rc = posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ);
#endif
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (rc != 0) {
        if (why) *why = std::string("cannot start ") + args[0] + ": " + std::strerror(rc);
        return false;
    }
    // The opener can outlive the window that launched it. The process owns
    // its reaper and joins it on exit.
    static caliper::BackgroundTasks reapers;
    reapers.start([pid] {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    });
    return true;
}
#endif

namespace {

// The link of Open in browser carries a single-use launch code (../api/api_server.h,
// THE BROWSER SESSION), so it never goes on a command line, where every local
// user can read it (ps). macOS opens it in this process through Launch Services,
// which hands it to the browser in an Apple event. Elsewhere the system's way
// to open a link is a command line (xdg-open, a browser's own arguments), thus
// the beta refuses there.
bool open_in_process(const BrowserLink& link, std::string* why) {
#ifdef __APPLE__
    const std::string& url = link.url();
    CFURLRef ref = CFURLCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(url.data()),
                                        static_cast<CFIndex>(url.size()), kCFStringEncodingUTF8, nullptr);
    if (!ref) {
        if (why) *why = "the link is not a URL";
        return false;
    }
    const OSStatus status = LSOpenCFURLRef(ref, nullptr);
    CFRelease(ref);
    if (status != noErr) {
        if (why) *why = "the browser did not open the link (Launch Services error " + std::to_string((int)status) + ")";
        return false;
    }
    return true;
#else
    (void)link;
    if (why)
        *why = "Open in browser runs on macOS only: here the link would reach the browser on a command line, which "
               "other programs can read";
    return false;
#endif
}

UrlOpener g_opener = nullptr;   // set_url_opener(): a test's

}  // namespace

void set_url_opener(UrlOpener opener) { g_opener = opener; }

bool open_in_default_browser(const BrowserLink& link, std::string* why) {
    return g_opener ? g_opener(link, why) : open_in_process(link, why);
}

}  // namespace caliper_host
