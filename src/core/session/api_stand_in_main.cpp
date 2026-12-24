// caliper-builder-host: a headless development tool that stands in for the
// command endpoints of the app's Caliper API, so that caliper-mcp and
// caliper-agent can be tested end to end before the libraries are wired into
// the app (design/builder-session.md, The stand-in host). The app's own
// API server replaces it at the wiring; it is not part of the product.
//
//   caliper-builder-host --workspace <dir> --api-dir <dir>
//                        [--port <n>] [--origin mcp|agent|api]
//                        [--approve allow|deny|ask]
//                        [--review none|<origin>,<origin>...]
//
// It opens the workspace as a Session, serves GET /v0/commands and
// POST /v0/commands/{name} on 127.0.0.1 (a free port unless --port says), and
// writes <api-dir>/api.json as the app writes its API file (mode 0600,
// removed on exit). The token in that file is for one origin, --origin (mcp
// unless given), and every call runs under it: a request's X-Caliper-Origin
// that names another origin is refused with 400, so a caller cannot raise its
// origin by leaving the header out or by naming another. One headless thread
// drains commands. --review names the origins whose blueprint edits wait for
// review, such as agent,mcp as the app has it by default; it is none unless
// given, so that a test written before review keeps its flow. A command that
// needs approval returns its ID, and the host prints one JSON line per pending approval
// on standard output, {"approval", "name", "origin", "group", "args",
// "review"}, where review is the diff and warnings of a blueprint edit or null.
// --approve decides what it gets: allow approves it and deny denies it, and
// the line then also carries "decided"; ask (the default) reads "allow <id>"
// or "deny <id>" lines on standard input. SIGTERM or SIGINT stops it cleanly:
// waiting requests are answered with command.shutdown, the API file is
// removed, and it exits with 0. It never prints the session token.
#include <core/session/command_server.h>
#include <core/session/session.h>

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: caliper-builder-host --workspace <dir> --api-dir <dir> [--port <n>] "
                 "[--origin mcp|agent|api] [--approve allow|deny|ask] [--review none|<origin>,<origin>...]\n");
}

}  // namespace

#ifdef _WIN32

int main() {
    std::fprintf(stderr, "caliper-builder-host runs on macOS and Linux only for now.\n");
    return 1;
}

#else

namespace {

// A signal can reach any thread, including a runtime thread that predates main.
// A byte stays readable even if the signal arrives before the input wait.
volatile std::sig_atomic_t stop_writer;

void on_signal(int) {
    const int saved = errno;
    const char stop = 1;
    while (::write(stop_writer, &stop, sizeof stop) < 0 && errno == EINTR) {}
    errno = saved;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace caliper_builder;
    std::string workspace;
    std::string api_dir;
    std::string approve = "ask";
    std::string review = "none";
    std::string origin_name = "mcp";
#ifdef CALIPER_TEST_CHECKPOINT
    std::string checkpoint_barrier;
#endif
    long port = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&](std::string* out) {
            if (i + 1 >= argc) return false;
            *out = argv[++i];
            return true;
        };
        std::string text;
        if (a == "--workspace" && value(&workspace)) continue;
        if (a == "--api-dir" && value(&api_dir)) continue;
        if (a == "--approve" && value(&approve)) continue;
        if (a == "--review" && value(&review)) continue;
        if (a == "--origin" && value(&origin_name)) continue;
#ifdef CALIPER_TEST_CHECKPOINT
        if (a == "--test-checkpoint-barrier" && value(&checkpoint_barrier)) continue;
#endif
        if (a == "--port" && value(&text)) {
            char* end = nullptr;
            port = std::strtol(text.c_str(), &end, 10);
            if (!end || *end != '\0' || port < 0 || port > 65535) {
                usage();
                return 2;
            }
            continue;
        }
        usage();
        return 2;
    }
    const auto origin = command_origin_from_name(origin_name);
    if (workspace.empty() || api_dir.empty() || (approve != "allow" && approve != "deny" && approve != "ask") ||
        !origin || (*origin != CommandOrigin::mcp && *origin != CommandOrigin::agent && *origin != CommandOrigin::api)) {
        usage();
        return 2;
    }

    int wake[2];
    // A full pipe already contains a stop. A signal handler must never wait for space.
    if (::pipe(wake) != 0 || ::fcntl(wake[1], F_SETFL, O_NONBLOCK) < 0 ||
        ::fcntl(wake[0], F_SETFD, FD_CLOEXEC) < 0 || ::fcntl(wake[1], F_SETFD, FD_CLOEXEC) < 0)
        return 1;
    stop_writer = wake[1];
    std::signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    SessionOptions session_options;
#ifdef CALIPER_TEST_CHECKPOINT
    if (!checkpoint_barrier.empty()) {
        session_options.before_checkpoint_publish = [arm = checkpoint_barrier] {
            if (std::ifstream(arm).good()) {
                std::ofstream(arm + ".ready").put('1');
                const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);  // test hang guard
                while (std::ifstream(arm).good()) {
                    if (std::chrono::steady_clock::now() >= end) throw std::runtime_error("Checkpoint barrier timed out.");
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
        };
    }
#endif
    session_options.review = ReviewSettings{false, false, false, false, false};
    if (review != "none") {
        std::size_t start = 0;
        while (start <= review.size()) {
            const std::size_t comma = review.find(',', start);
            const std::string name = review.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            const auto origin = command_origin_from_name(name);
            if (!origin) {
                usage();
                return 2;
            }
            session_options.review.set(*origin, true);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    }

    Session::Open opened = Session::open(workspace, session_options);
    if (opened.error) {
        std::fprintf(stderr, "caliper-builder-host: the workspace could not be opened: %s (%s)\n",
                     opened.error.message.c_str(), opened.error.code.c_str());
        return 1;
    }
    Session& session = *opened.session;

    CommandServerOptions options;
    options.port = static_cast<std::uint16_t>(port);
    options.token = generate_session_token();
    options.origin = *origin;
    CommandServer server(session, options);
    if (Error e = server.start()) {
        std::fprintf(stderr, "caliper-builder-host: %s\n", e.message.c_str());
        return 1;
    }
    std::string api_file;
    if (Error e = write_api_file(api_dir, server.port(), options.token, &api_file, options.origin == CommandOrigin::mcp)) {
        std::fprintf(stderr, "caliper-builder-host: %s\n", e.message.c_str());
        server.stop();
        return 1;
    }
    std::fprintf(stderr,
                 "caliper-builder-host: the command endpoints listen on http://127.0.0.1:%u/v0; the API file is %s; "
                 "origin: %s; approvals: %s; review: %s\n",
                 static_cast<unsigned>(server.port()), api_file.c_str(), origin_name.c_str(), approve.c_str(),
                 review.c_str());

    std::set<std::string> announced;
    session.queue().start_headless([&] {
        session.publish_frame();
        for (const PendingApproval& p : session.registry().pending_approvals()) {
            if (!announced.insert(p.approval).second) continue;
            nlohmann::json line{{"approval", p.approval},
                                {"name", p.invocation.name},
                                {"origin", command_origin_name(p.invocation.origin)},
                                {"group", p.invocation.group.empty() ? nlohmann::json() : nlohmann::json(p.invocation.group)},
                                {"args", p.invocation.args},
                                {"review", p.review}};
            if (approve == "allow") {
                line["decided"] = "allow";
                session.queue().approve(p.approval);
            } else if (approve == "deny") {
                line["decided"] = "deny";
                session.queue().deny(p.approval);
            }
            std::printf("%s\n", line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).c_str());
            std::fflush(stdout);
        }
    });
    std::string input;
    // Only interactive approval reads stdin. A negative descriptor disables that poll entry.
    pollfd inputs[] = {{wake[0], POLLIN, 0}, {approve == "ask" ? STDIN_FILENO : -1, POLLIN, 0}};
    for (;;) {
        if (::poll(inputs, 2, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (inputs[0].revents) break;
        if (inputs[1].revents) {
            char buf[1024];
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
            if (n <= 0) {
                if (n == 0 || errno != EINTR) inputs[1].fd = -1;
            } else {
                input.append(buf, static_cast<std::size_t>(n));
                std::size_t eol;
                while ((eol = input.find('\n')) != std::string::npos) {
                    const std::string line = input.substr(0, eol);
                    input.erase(0, eol + 1);
                    if (line.rfind("allow ", 0) == 0) session.queue().approve(line.substr(6));
                    else if (line.rfind("deny ", 0) == 0) session.queue().deny(line.substr(5));
                }
                if (input.size() > 4096) input.clear();
            }
        }
    }

    std::signal(SIGTERM, SIG_IGN);
    std::signal(SIGINT, SIG_IGN);
    ::close(wake[0]);
    ::close(wake[1]);
    remove_api_file(api_file);
    session.queue().shutdown(End(EndReason::shutdown, "The owner of the session ended."));
    server.stop();
    session.close();
    std::fprintf(stderr, "caliper-builder-host: stopped\n");
    return 0;
}

#endif
