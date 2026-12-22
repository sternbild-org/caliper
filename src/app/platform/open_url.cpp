// Opening a link of the browser viewer in the default browser (open_url.h).
#include "app/platform/open_url.h"

#include "protocol/base/app_paths.h"
#include "protocol/caliper_versions.gen.h"
#include "protocol/net/hub.h"
#include "core/names_gen.h"

#include <cctype>
#include <cstring>
#include <string>
#include <thread>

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

bool viewer_link_openable(const std::string& url) {
    static const char kStart[] = "http://127.0.0.1:";
    if (url.size() > 1024 || url.compare(0, sizeof kStart - 1, kStart) != 0) return false;
    size_t i = sizeof kStart - 1;
    const size_t digits = i;
    while (i < url.size() && std::isdigit((unsigned char)url[i])) ++i;
    if (i == digits || i - digits > 5) return false;
    static const char kPage[] = "/" CALIPER_VERSION_HTTP_API_PREFIX "/blueprint?";
    if (url.compare(i, sizeof kPage - 1, kPage) != 0) return false;
    // The query: the token, then at most one instrument and the audio flag that
    // AppApi::browser_link() adds when the app plays sound, and nothing else.
    std::string query = url.substr(i + sizeof kPage - 1), token, instrument;
    bool has_instrument = false, has_audio = false;
    while (!query.empty()) {
        const size_t amp = query.find('&');
        const std::string part = query.substr(0, amp);
        query = amp == std::string::npos ? std::string() : query.substr(amp + 1);
        if (part.rfind("token=", 0) == 0 && token.empty()) {
            token = part.substr(6);
            if (token.empty()) return false;
            for (const char c : token)
                if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') return false;
        } else if (part.rfind("instrument=", 0) == 0 && !has_instrument) {
            has_instrument = true;
            instrument = part.substr(11);
        } else if (part == "audio=1" && !has_audio) {
            has_audio = true;
        } else {
            return false;
        }
        if (amp == std::string::npos) break;
    }
    return !token.empty() && (!has_instrument || viewer_instrument_id(instrument));
}

bool viewer_instrument_id(const std::string& id) {
    // The workspace's rule for an instrument id, the blueprint format's: a lower-case
    // letter, then at most 63 lower-case letters, digits, _ or -.
    if (id.empty() || id.size() > 64 || id[0] < 'a' || id[0] > 'z') return false;
    for (const char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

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
    // It hands its work over and exits; it is reaped off the calling thread.
    std::thread([pid] {
        int status = 0;
        waitpid(pid, &status, 0);
    }).detach();
    return true;
}
#endif

namespace {

// The link of Open in browser carries a single-use launch code (../api/api_server.h,
// THE BROWSER SESSION), so it never goes on a command line, where every local
// user can read it (ps). macOS opens it in this process through Launch Services,
// which hands it to the browser in an Apple event. Linux opens a link from a
// command line (xdg-open, then the browser's own arguments), thus it gets only
// the file URL of the redirect page (open_in_default_browser()). Windows refuses
// in this beta.
bool open_in_process(const std::string& url, std::string* why) {
#ifdef __APPLE__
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
#elif !defined(_WIN32)
    // The desktop's opener of a file: the default browser for an HTML page.
    return spawn_detached({"xdg-open", url}, why);
#else
    (void)url;
    if (why)
        *why = "Open in browser does not run on Windows: here the link would reach the browser on a command line, "
               "which other programs can read";
    return false;
#endif
}

UrlOpener g_opener = nullptr;   // set_url_opener(): a test's

}  // namespace

void set_url_opener(UrlOpener opener) { g_opener = opener; }

std::string redirect_page_text(const std::string& url) {
    // The link holds no character to escape in HTML but & (viewer_link_openable()).
    std::string href;
    for (const char c : url) href += c == '&' ? std::string("&amp;") : std::string(1, c);
    const std::string title(caliper_names::kProductWebTitle);
    // A refresh of 0 seconds goes to the link at once. The anchor is for a
    // browser that does not follow a refresh.
    return "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta http-equiv=\"refresh\" content=\"0;url=" + href + "\">\n<title>" + title +
           "</title>\n</head>\n<body>\n<p><a href=\"" + href + "\">" + title + "</a></p>\n</body>\n</html>\n";
}

std::string file_url(const std::string& path) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out = "file://";
    for (const char c : path) {
        const unsigned char b = static_cast<unsigned char>(c);
        if (std::isalnum(b) || c == '.' || c == '_' || c == '~' || c == '-' || c == '/') {
            out += c;
        } else {
            out += '%';
            out += kHex[b >> 4];
            out += kHex[b & 15];
        }
    }
    return out;
}

std::string browser_redirect_page() {
#if defined(__APPLE__) || defined(_WIN32)
    return {};
#else
    // Each process that shares the data folder must replace only its own launch code.
    return caliper::app_data_path("browser-open-" + std::to_string(::getpid()) + ".html");
#endif
}

bool open_in_default_browser(const std::string& url, const std::string& redirect, std::string* why) {
    if (!viewer_link_openable(url)) {
        if (why) *why = std::string("not a link of ") + std::string(caliper_names::kProductWebTitle);
        return false;
    }
#if defined(__APPLE__) || defined(_WIN32)
    (void)redirect;
    const std::string& target = url;
#else
    // Mode 0600, through a temporary file renamed over the last link's page:
    // only the person reads the launch code in it.
    if (redirect.empty() || redirect.front() != '/') {
        if (why) *why = "the redirect page has no folder";
        return false;
    }
    std::string err;
    if (!caliper_net::write_hub_file(redirect, redirect_page_text(url), &err)) {
        if (why) *why = err;
        return false;
    }
    const std::string target = file_url(redirect);
#endif
    return g_opener ? g_opener(target, why) : open_in_process(target, why);
}

}  // namespace caliper_host
