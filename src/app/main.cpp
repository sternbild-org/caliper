// Dispatch Caliper CLI or run Caliper App on the main thread. The entry
// point owns the app and returns the command or startup status to the OS.
#include "app/application/application.h"
#include "app/api/app_api.h"
#include "app/platform/login_shell_env.h"
#include "app/shell/shot.h"
#include "cli/cli.h"
#include "core/names_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "runtime/instrument_host/negotiation.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include "runtime/live/live_net_source.h"
#include <algorithm>
#include <utility>
#endif
#endif

using caliper_app::CaliperApp;

int main(int argc, char** argv) {
    // The command line is read before anything opens a window.
    caliper_host::CommandLine cl = caliper_host::parse_command_line(argc, argv);
    if (!cl.error.empty()) {
        std::fprintf(stderr, "caliper: %s\n%s", cl.error.c_str(),
                     caliper_host::usage_text());
        return 2;
    }
    using Command = caliper_host::CommandLine::Command;
    if (cl.command == Command::Help) {
        std::fputs(caliper_host::usage_text(), stdout);
        return 0;
    }
#ifdef _WIN32
    // What the Windows build refuses for now (cli.h), before anything
    // starts. CALIPER_API, a setting rather than this command line's request,
    // is said to be ignored, and the app starts without the API.
    if (const char* what = caliper_host::windows_unavailable(cl)) {
        std::fprintf(stderr, "caliper: %s\n", caliper_host::windows_unavailable_message(what).c_str());
        return 1;
    }
    if (const char* v = std::getenv(caliper_env::kApi); v && std::strcmp(v, "1") == 0) {
        const std::string api_name(caliper_names::kProductHttpApiTitle);
        std::fprintf(stderr, "caliper: %s is ignored: %s\n", caliper_env::kApi,
                     caliper_host::windows_unavailable_message(api_name.c_str()).c_str());
    }
#endif
    if (cl.command == Command::Shot) {
        // The instrument page drawn into an offscreen canvas and written as a
        // PNG (shell/shot.h). No window, no GLFW, no Dock icon.
        return caliper_host::run_shot(cl);
    }
    if (cl.command != Command::Run && cl.command != Command::Dev) {
        // A subcommand runs and exits here; the app never starts, and no
        // store opens. Only install writes, and only to the user instruments
        // folder; the others create nothing in the app-data folder.
        const bool reads_instruments = cl.command == Command::List ||
                                       cl.command == Command::Check ||
                                       cl.command == Command::Install ||
                                       cl.command == Command::Build;
        caliper_host::CliContext ctx;
        ctx.caps = caliper_host::host_caps();
        ctx.sdk_version = caliper_host::host_sdk_version();
        if (reads_instruments) {
            ctx.user_dir = caliper::user_instruments_dir();
            ctx.shipped_dir = caliper::shipped_instruments_dir();
            // Read only: nothing is created in the app-data folder.
            ctx.data_root =
                (std::filesystem::path(caliper::app_data_location()) / "data").string();
        }
        ctx.instrument_path_env = std::getenv(caliper_env::kInstrumentPath);
        if (cl.command == Command::List)   // the blueprint-based instruments the app would list
            ctx.workspace_dir =
                caliper_host::workspace_choice(cl, std::getenv(caliper_env::kWorkspace), caliper::default_workspace_dir()).dir;
        ctx.exe_dir = caliper::executable_dir();   // build: the SDK may be installed beside it
        ctx.input = &std::cin;
#ifdef _WIN32
        ctx.input_is_tty = _isatty(_fileno(stdin)) != 0;
#else
        ctx.input_is_tty = ::isatty(STDIN_FILENO) != 0;
#endif
        if (cl.command == Command::Serve) {
            // Producers on this machine find the hub here (0600, removed on exit).
            const char* hub_file = std::getenv(caliper_env::kHubFile);
            ctx.hub_file = hub_file && *hub_file ? std::string(hub_file)
                                                 : caliper::app_data_path("hub.json");
        }
        return caliper_host::run_subcommand(cl, ctx, std::cout, std::cerr);
    }
    if (cl.command == Command::Dev) {
        std::error_code ec;
        if (!std::filesystem::is_directory(cl.instrument_dirs.front(), ec)) {
            std::fprintf(stderr, "caliper: not a folder: %s\n",
                         cl.instrument_dirs.front().c_str());
            return 1;
        }
    }

#ifndef _WIN32
    if (cl.url == "-") {
#ifdef __APPLE__
        if (::isatty(STDIN_FILENO)) {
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
        cl.url = std::move(link.ws_url);
        if (!link.session.empty()) cl.url += "&session=" + link.session;
#else
        std::fputs("caliper: attaching to a stream from stdin requires macOS\n", stderr);
        return 1;
#endif
    }
#endif

    std::cout << "=== " << caliper_names::kProductAppTitle << " ===" << std::endl;

    // --hidden or CALIPER_HIDDEN=1: the real app with its window never shown,
    // a testing aid, which never uses your own app-data folder: without
    // CALIPER_DATA_DIR it stops at the first lookup (../protocol/base/app_paths.h, THE GUARD).
    // A headless session has no window to hide, so it ignores CALIPER_HIDDEN.
    const char* hidden_env = std::getenv(caliper_env::kHidden);
    const bool hidden = cl.hidden || (!cl.headless && hidden_env && std::strcmp(hidden_env, "1") == 0);
    if (hidden) {
        static const std::string hidden_env_guard =
            std::string("the hidden app (") + caliper_env::kHidden + "=1)";
        caliper::app_data_guard(cl.hidden ? "the hidden app (--hidden)" : hidden_env_guard.c_str());
    }
    const caliper_host::LoginShellResult shell_env = caliper_host::load_login_shell_environment();
    if (shell_env.ran && !shell_env.ok) {
        std::fprintf(stderr, "caliper: login shell environment skipped (%s)\n", shell_env.error.c_str());
    }
    CaliperApp app(cl.instrument_dirs, hidden, cl.headless);
    app.choose_launch_workspace(cl);
    // initialize() prints its own refusal, such as the renderer's.
    if (!app.initialize()) return 1;
    // A signal handler can set sig_atomic_t. The frame thread must close
    // the window and flush checkpoints. Only the hidden app and a headless
    // session take Ctrl+C: neither has a window that a person can close.
    static volatile std::sig_atomic_t stop_requested = 0;
    const auto request_stop = [](int) { stop_requested = 1; };
    void (*old_int)(int) = SIG_DFL;
    const bool takes_interrupt = hidden || cl.headless;
    if (takes_interrupt) old_int = std::signal(SIGINT, request_stop);
    const auto old_term = std::signal(SIGTERM, request_stop);
    app.start_session(cl);
    if (caliper_host::api_wanted(cl)) app.start_api(cl);
    if (!cl.url.empty()) app.attach_at_start(cl.url);

    app.run(stop_requested);
    app.cleanup();
    std::signal(SIGTERM, old_term);
    if (takes_interrupt) std::signal(SIGINT, old_int);
    return 0;
}
