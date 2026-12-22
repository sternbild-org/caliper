#pragma once
// ============================================================================
// The caliper executable's command line. It is parsed before any window,
// AppKit, GLFW or renderer exists. `caliper` with no subcommand and
// `caliper dev` start the app; every other subcommand runs and exits without
// starting it, so it never shows a window. `shot` draws the app's instrument page
// into an offscreen canvas (shot.h) and opens no window either.
//
//   caliper [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden]
//           [--workspace <dir>]               start the app
//   caliper dev <folder> [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]
//               [--hidden] [--workspace <dir>] start the app, <folder> searched first
//   caliper list [--instruments <dir>]... [--workspace <dir>]
//                                             list the instruments in search order
//   caliper check <folder>                    run the pre-load checks on <folder>
//   caliper install <folder>                  check, then copy into the user folder
//   caliper new <name> [<dir>]                create an instrument from a template
//   caliper build <folder>                    configure and build it, then check it
//   caliper info                              print versions and served services
//   caliper shot [--instruments <dir>]... --launch <id> [--size <W>x<H>]
//                [--frames <N>] --out <file.png> [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]
//                [--workspace <dir>]          write the instrument page as a PNG
//   caliper serve [--port <n>] [--token-file <file>] [--assets <dir>]
//                                             run the hub of wire protocol v3
//   caliper setup [<feature>...] [--list] [--python] [--json]
//   caliper setup --remove <feature>...
//                                             manage optional Python features
//   caliper demo [list | install <id> | update [<id>] | remove <id>]
//                [--accept-license] [--no-models] [--json]
//                                             manage built-in and external demos
//   caliper --help                            print the usage
//
// `--instruments <dir>` (or `--instruments=<dir>`) adds a development folder to the
// search, before CALIPER_INSTRUMENT_PATH and the installed folders; it may be
// given more than once, and the folders are searched in the order given.
// A development folder without manifests whose instruments/ subfolder has some,
// such as an instrument's build folder, stands for that subfolder
// (resolve_instrument_folder); dev, check and install resolve their folder the
// same way.
//
// `caliper serve` runs the hub (../protocol/net/hub.h) on 127.0.0.1 until SIGINT or
// SIGTERM; it needs no window, renderer or GPU either. --port, --token-file
// and --assets apply only to it. `--allow-control` lets the hub forward
// viewers' controls (wire protocol 3.1) to their session's script: with serve,
// and with --api for the stream of Caliper API. Off without it.
//
// `--api` serves Caliper API v0 (../app/api/api_server.h) on 127.0.0.1 while the app
// runs: with no subcommand, with dev, and with shot, whose offscreen canvas
// is the app's windowless mode. `--api-port <n>` chooses its port (7341
// without it, 0 for any free port) and needs --api. `--api-token-file <file>`
// reads the person's session token from the first line of <file>, with the
// checks of serve's --token-file (../protocol/net/hub.h, read_token_file), and needs
// --api. The parser makes <file> absolute. With it, the start line names the
// file and not the token, as Jupyter Server logs no token that it did not
// generate.
//
// `--url <link>` (or `--url=<link>`) attaches the app to a stream of wire
// protocol v3 as soon as it starts, as the attach pane's stream link does: the
// ws:// link of a viewer or the http:// page link, holding the session token.
// On macOS, `--url -` (or `--url=-`) reads one link from non-interactive stdin.
// The app validates that link before startup and omits it from input errors.
// It applies to starting the app and to dev; a link that does not attach
// leaves the app on its landing page and says why in Activity.
//
// `--hidden` (or CALIPER_HIDDEN=1), a testing aid, runs the real app with
// its window never shown. CaliperApp creates it without a Dock icon, menu bar or focus.
// It applies to starting the app and to dev.
//
// `--headless` runs a headless session: the app with no window, drawing into
// the renderer's offscreen canvas, so that it needs no display server. Caliper
// API is its only client, thus it needs `--api`. It applies to starting the app
// and to dev, and not with `--hidden`, which asks for a window.
//
// `--workspace <dir>` (or `--workspace=<dir>`) names the builder's workspace
// folder (src/app/builder/app_session.h) for the app, dev and shot, in place
// of CALIPER_WORKSPACE and of workspace/ under the app-data folder
// (workspace_choice below). A workspace that cannot be opened leaves the app
// running without the builder and says why.
//
// On Windows, `serve`, `build`, `setup`, `demo`, `--api` and `--url` are
// refused before anything starts, with one message (windows_unavailable below).
//
// Exit codes: 0 success; 1 a check failed, nothing was found, or a file
// operation failed; 2 the command line is wrong (the usage goes to stderr).
//
// Header-only but for serve's signal handler and `new` (cli.cpp) and
// `build` (cli_build.cpp), and free of any graphics dependency: main() dispatches here
// and the tests call the same functions with their own CliContext. `shot`
// needs the renderer, so only its parsing is here and main() runs it
// (run_shot in shot.h).
// ============================================================================
#include "protocol/env_gen.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "core/names_gen.h"
#include "runtime/instrument_host/negotiation.h"
#include <algorithm>
#include <filesystem>
#include <istream>
#include <ostream>
#include <string>
#include <system_error>
#include <vector>
#include <utility>

namespace caliper_host {

struct CommandLine {
    enum class Command { Run, Help, Dev, List, Check, Install, New, Build, Info, Shot, Serve, Setup, Demo };
    Command command = Command::Run;
    std::vector<std::string> instrument_dirs;   // dev's folder, then --instruments, in order
    std::vector<std::string> operands;          // the subcommand's operands
    // serve
    int port = -1;                          // --port; -1: kDefaultHubPort
    std::string token_file;                 // --token-file
    std::string assets_dir;                 // --assets
    // setup
    bool setup_list = false;                // --list
    bool setup_python = false;              // --python
    bool setup_json = false;                // --json
    bool setup_remove = false;              // --remove
    // demo
    bool demo_accept_license = false;       // --accept-license
    bool demo_no_models = false;            // --no-models
    bool demo_json = false;                 // --json (when command is Demo)
    // Caliper API (the app, dev and shot)
    bool api = false;                       // --api
    int api_port = -1;                      // --api-port; -1: caliper_api::kDefaultPort
    std::string api_token_file;             // --api-token-file: the person's session token
    bool hidden = false;                    // --hidden: the app's window is never shown
    bool headless = false;                  // --headless: no window, an offscreen canvas
    std::string url;                        // --url: a stream link, or "-" for stdin
    bool allow_control = false;             // --allow-control: the hub forwards controls
    std::string workspace;                  // --workspace: the builder's workspace folder
    std::string error;                      // set: print it and the usage, exit 2

    // shot's options, with their defaults.
    std::string launch_id;                  // --launch <id>
    int width = 1600;                       // --size <W>x<H>, in pixels
    int height = 1000;
    int frames = 60;                        // --frames <N>
    std::string out;                        // --out <file.png>
};

inline const char* usage_text() {
    return "usage: caliper [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden]\n"
           "               [--headless] [--workspace <dir>]\n"
           "       caliper dev <folder> [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\n"
           "                   [--hidden] [--headless] [--workspace <dir>]\n"
           "       caliper list [--instruments <dir>]... [--workspace <dir>]\n"
           "       caliper check <folder>\n"
           "       caliper install <folder>\n"
           "       caliper new <name> [<dir>]\n"
           "       caliper build <folder>\n"
           "       caliper info\n"
           "       caliper shot [--instruments <dir>]... --launch <id> [--size <W>x<H>]\n"
           "                    [--frames <N>] --out <file.png> [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\n"
           "                    [--workspace <dir>]\n"
           "       caliper serve [--port <n>] [--token-file <file>] [--assets <dir>] [--allow-control]\n"
           "       caliper setup [<feature>...] [--list] [--python] [--json]\n"
           "       caliper setup --remove <feature>...\n"
           "       caliper demo [list | install <id> | update [<id>] | remove <id>] [--accept-license] [--no-models] [--json]\n"
           "       caliper --help\n"
           "       On macOS, --url - reads one stream link from non-interactive stdin.\n";
}

namespace cli_detail {

// A whole number from lo to hi written in decimal digits only, or -1.
inline int parse_count(const std::string& s, int lo, int hi) {
    if (s.empty() || s.size() > 9) return -1;
    int n = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return -1;
        n = n * 10 + (c - '0');
    }
    return n >= lo && n <= hi ? n : -1;
}

} // namespace cli_detail

// The largest side `shot --size` accepts: the largest texture side that Metal
// supports on Apple GPUs, and that desktop Vulkan drivers commonly support.
constexpr int kShotMaxSide = 16384;

// The port `caliper serve` listens on without --port.
constexpr int kDefaultHubPort = 7340;

// ---- what the Windows build refuses for now ------------------------------------
// The network stream, the hub, Caliper API and `caliper build` compile on
// Windows, and the in-process tests of the WebSocket layer, the hub and the
// API run there, but none of them has run on Windows as a process yet, and
// the network source that --url attaches through is macOS-only, as the live
// attach is. So the Windows build refuses them before anything starts:
// main() prints windows_unavailable_message() and exits with 1. The function
// is pure and platform-neutral, so the tests check it everywhere.
inline const char* windows_unavailable(const CommandLine& cl) {
    using C = CommandLine::Command;
    if (cl.command == C::Serve) return "caliper serve";
    if (cl.command == C::Build) return "caliper build";
    if (cl.command == C::Setup) return "caliper setup";
    if (cl.command == C::Demo) return "caliper demo";
    if (cl.command != C::Run && cl.command != C::Dev && cl.command != C::Shot) return nullptr;
    if (cl.api) {
        static const std::string kApi = std::string(caliper_names::kProductHttpApiTitle) + " (--api)";
        return kApi.c_str();
    }
    if (!cl.url.empty()) return "attaching to a stream (--url)";
    return nullptr;
}

inline std::string windows_unavailable_message(const char* what) {
    return std::string(what) + " is not available on Windows";
}

inline CommandLine parse_command_line(int argc, const char* const* argv) {
    using C = CommandLine::Command;
    CommandLine cl;
    const std::string kInstruments = "--instruments";
    bool have_command = false;
    // shot's options, in the order of their first appearance.
    std::vector<std::string> shot_options;
    std::vector<std::string> serve_options;   // given, to refuse them elsewhere
    std::vector<std::string> setup_options;   // given, to refuse them elsewhere
    std::vector<std::string> demo_options;    // given, to refuse them elsewhere
    bool json_option = false;                 // --json (setup and demo)
    bool api_port_given = false;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i] ? argv[i] : "";
        // macOS passes -psn_<number> to an app that Finder launches on older
        // systems; it is not ours to read.
        if (arg.rfind("-psn_", 0) == 0) continue;
        if (arg == "--help" || arg == "-h") {
            cl.command = C::Help;
            cl.operands.clear();
            cl.instrument_dirs.clear();
            return cl;
        }
        if (arg == kInstruments || arg.rfind(kInstruments + "=", 0) == 0) {
            std::string dir;
            if (arg == kInstruments) {
                if (i + 1 < argc && argv[i + 1]) dir = argv[++i];
            } else {
                dir = arg.substr(kInstruments.size() + 1);
            }
            // "--instruments --help" names no folder: an option is never one.
            if (dir.empty() || dir.rfind("--", 0) == 0) {
                cl.error = "--instruments needs a folder";
                return cl;
            }
            cl.instrument_dirs.push_back(dir);
            continue;
        }
        // shot's options: --launch, --size, --frames and --out, each with its
        // value as the next argument or after '='.
        bool shot_option = false;
        for (const std::string opt : {"--launch", "--size", "--frames", "--out"}) {
            if (arg != opt && arg.rfind(opt + "=", 0) != 0) continue;
            shot_option = true;
            std::string value;
            if (arg == opt) {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(opt.size() + 1);
            }
            if (std::find(shot_options.begin(), shot_options.end(), opt) !=
                shot_options.end()) {
                cl.error = opt + " is given twice";
                return cl;
            }
            shot_options.push_back(opt);
            if (value.empty() || value.rfind("--", 0) == 0) {
                cl.error = opt + (opt == "--launch"   ? " needs an instrument id"
                                  : opt == "--size"   ? " needs a size such as 1600x1000"
                                  : opt == "--frames" ? " needs a number of frames"
                                                      : " needs a file");
                return cl;
            }
            if (opt == "--launch") {
                cl.launch_id = value;
            } else if (opt == "--out") {
                cl.out = value;
            } else if (opt == "--frames") {
                cl.frames = cli_detail::parse_count(value, 1, 100000);
                if (cl.frames < 0) {
                    cl.error = "--frames takes a whole number from 1 to 100000: " + value;
                    return cl;
                }
            } else {
                const size_t x = value.find('x');
                const int w = x == std::string::npos
                                  ? -1
                                  : cli_detail::parse_count(value.substr(0, x), 1, kShotMaxSide);
                const int h = x == std::string::npos
                                  ? -1
                                  : cli_detail::parse_count(value.substr(x + 1), 1, kShotMaxSide);
                if (w < 0 || h < 0) {
                    cl.error = "--size takes <W>x<H>, each from 1 to " +
                               std::to_string(kShotMaxSide) + " pixels, such as 1600x1000: " +
                               value;
                    return cl;
                }
                cl.width = w;
                cl.height = h;
            }
            break;
        }
        if (shot_option) continue;
        // Controls through the hub (serve, or the stream of --api): a flag.
        if (arg == "--allow-control") {
            cl.allow_control = true;
            continue;
        }
        if (arg.rfind("--allow-control=", 0) == 0) {
            cl.error = "--allow-control takes no value";
            return cl;
        }
        // The hidden window (a testing aid): a flag.
        if (arg == "--hidden") {
            cl.hidden = true;
            continue;
        }
        if (arg.rfind("--hidden=", 0) == 0) {
            cl.error = "--hidden takes no value";
            return cl;
        }
        // A session with no window (a headless session): a flag.
        if (arg == "--headless") {
            cl.headless = true;
            continue;
        }
        if (arg.rfind("--headless=", 0) == 0) {
            cl.error = "--headless takes no value";
            return cl;
        }
        // A stream to attach to at start: --url <link>.
        if (arg == "--url" || arg.rfind("--url=", 0) == 0) {
            std::string value;
            if (arg == "--url") {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(std::string("--url=").size());
            }
            if (value.empty() || value.rfind("--", 0) == 0) {
                cl.error = "--url needs a stream link";
                return cl;
            }
            if (!cl.url.empty()) {
                cl.error = "--url is given twice";
                return cl;
            }
            cl.url = value;
            continue;
        }
        // The builder's workspace: --workspace <dir>.
        if (arg == "--workspace" || arg.rfind("--workspace=", 0) == 0) {
            std::string value;
            if (arg == "--workspace") {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(std::string("--workspace=").size());
            }
            if (value.empty() || value.rfind("--", 0) == 0) {
                cl.error = "--workspace needs a folder";
                return cl;
            }
            if (!cl.workspace.empty()) {
                cl.error = "--workspace is given twice";
                return cl;
            }
            cl.workspace = value;
            continue;
        }
        // Caliper API: --api, a flag, and --api-port <n>.
        if (arg == "--api") {
            cl.api = true;
            continue;
        }
        if (arg.rfind("--api=", 0) == 0) {
            cl.error = "--api takes no value; choose the port with --api-port <n>";
            return cl;
        }
        if (arg == "--api-port" || arg.rfind("--api-port=", 0) == 0) {
            std::string value;
            if (arg == "--api-port") {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(std::string("--api-port=").size());
            }
            if (value.empty() || value.rfind("--", 0) == 0) {
                cl.error = "--api-port needs a number";
                return cl;
            }
            if (api_port_given) {
                cl.error = "--api-port is given twice";
                return cl;
            }
            api_port_given = true;
            cl.api_port = cli_detail::parse_count(value, 0, 65535);
            if (cl.api_port < 0) {
                cl.error = "--api-port needs a number from 0 to 65535, not " + value;
                return cl;
            }
            continue;
        }
        // The person's session token of Caliper API: --api-token-file <file>.
        if (arg == "--api-token-file" || arg.rfind("--api-token-file=", 0) == 0) {
            std::string value;
            if (arg == "--api-token-file") {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(std::string("--api-token-file=").size());
            }
            if (value.empty() || value.rfind("--", 0) == 0) {
                cl.error = "--api-token-file needs a file";
                return cl;
            }
            if (!cl.api_token_file.empty()) {
                cl.error = "--api-token-file is given twice";
                return cl;
            }
            // Absolute now, from the folder the command started in: the app
            // reads the file after glfwInit(), which moves a bundled app into
            // Caliper.app/Contents/Resources (GLFW_COCOA_CHDIR_RESOURCES), as
            // workspace_choice() makes --workspace absolute.
            std::error_code ec;
            const std::filesystem::path abs = std::filesystem::absolute(std::filesystem::path(value), ec);
            cl.api_token_file = ec ? value : abs.lexically_normal().string();
            continue;
        }
        // The options of serve: --port, --token-file, --assets.
        bool serve_option = false;
        for (const char* opt : {"--port", "--token-file", "--assets"}) {
            const std::string o = opt;
            if (arg != o && arg.rfind(o + "=", 0) != 0) continue;
            serve_option = true;
            std::string value;
            if (arg == o) {
                if (i + 1 < argc && argv[i + 1]) value = argv[++i];
            } else {
                value = arg.substr(o.size() + 1);
            }
            if (value.empty()) {
                cl.error = o + (o == "--port" ? " needs a number" : o == "--assets" ? " needs a folder" : " needs a file");
                return cl;
            }
            if (o == "--port") {
                int port = 0;
                bool ok = value.size() <= 5;
                for (char c : value) ok = ok && c >= '0' && c <= '9';
                if (ok) port = std::stoi(value);
                if (!ok || port > 65535) {
                    cl.error = "--port needs a number from 0 to 65535, not " + value;
                    return cl;
                }
                cl.port = port;
            } else if (o == "--token-file") {
                cl.token_file = value;
            } else {
                cl.assets_dir = value;
            }
            serve_options.push_back(o);
        }
        if (serve_option) continue;
        // Shared option of setup and demo: --json.
        if (arg == "--json") {
            json_option = true;
            continue;
        }
        if (arg.rfind("--json=", 0) == 0) {
            cl.error = "--json takes no value";
            return cl;
        }
        // The options of setup: --list, --python, --remove.
        bool setup_option = false;
        for (const char* opt : {"--list", "--python", "--remove"}) {
            const std::string o = opt;
            if (arg == o) {
                setup_option = true;
                if (o == "--list") cl.setup_list = true;
                else if (o == "--python") cl.setup_python = true;
                else cl.setup_remove = true;
                setup_options.push_back(o);
                break;
            }
            if (arg.rfind(o + "=", 0) == 0) {
                cl.error = o + " takes no value";
                return cl;
            }
        }
        if (setup_option) continue;
        // The options of demo: --accept-license, --no-models.
        bool demo_option = false;
        for (const char* opt : {"--accept-license", "--no-models"}) {
            const std::string o = opt;
            if (arg == o) {
                demo_option = true;
                if (o == "--accept-license") cl.demo_accept_license = true;
                else cl.demo_no_models = true;
                demo_options.push_back(o);
                break;
            }
            if (arg.rfind(o + "=", 0) == 0) {
                cl.error = o + " takes no value";
                return cl;
            }
        }
        if (demo_option) continue;
        if (arg.size() > 1 && arg[0] == '-') {
            cl.error = "unknown option: " + arg;
            return cl;
        }
        if (!have_command) {
            have_command = true;
            if (arg == "dev") cl.command = C::Dev;
            else if (arg == "list") cl.command = C::List;
            else if (arg == "check") cl.command = C::Check;
            else if (arg == "install") cl.command = C::Install;
            else if (arg == "new") cl.command = C::New;
            else if (arg == "build") cl.command = C::Build;
            else if (arg == "info") cl.command = C::Info;
            else if (arg == "shot") cl.command = C::Shot;
            else if (arg == "serve") cl.command = C::Serve;
            else if (arg == "setup") cl.command = C::Setup;
            else if (arg == "demo") cl.command = C::Demo;
            else if (arg == "help") cl.command = C::Help;
            else {
                cl.error = "unknown command: " + arg;
                return cl;
            }
            continue;
        }
        cl.operands.push_back(arg);
    }

    if (json_option) {
        if (cl.command == C::Setup) cl.setup_json = true;
        else if (cl.command == C::Demo) cl.demo_json = true;
    }

    auto operands = [&](size_t lo, size_t hi, const char* name) {
        if (cl.operands.size() < lo || cl.operands.size() > hi)
            cl.error = std::string(name) +
                       (lo == hi ? (lo == 0 ? " takes no operands"
                                            : " takes one folder")
                                 : " takes a name and an optional folder");
    };
    switch (cl.command) {
        case C::Run:
        case C::Help:
            break;
        case C::Dev:
            operands(1, 1, "dev");
            if (cl.error.empty())   // the dev folder is searched first
                cl.instrument_dirs.insert(cl.instrument_dirs.begin(), cl.operands[0]);
            break;
        case C::List: operands(0, 0, "list"); break;
        case C::Info: operands(0, 0, "info"); break;
        case C::Serve: operands(0, 0, "serve"); break;
        case C::Check: operands(1, 1, "check"); break;
        case C::Install: operands(1, 1, "install"); break;
        case C::New: operands(1, 2, "new"); break;
        case C::Build: operands(1, 1, "build"); break;
        case C::Shot:
            operands(0, 0, "shot");
            if (cl.error.empty() && cl.launch_id.empty())
                cl.error = "shot needs --launch <id>";
            else if (cl.error.empty() && cl.out.empty())
                cl.error = "shot needs --out <file.png>";
            break;
        case C::Setup:
            if (cl.setup_remove) {
                if (cl.setup_list || cl.setup_python || cl.setup_json) {
                    cl.error = "--remove cannot be combined with --list, --python or --json";
                } else if (cl.operands.empty()) {
                    cl.error = "setup --remove needs at least one feature";
                } else {
                    for (const std::string& op : cl.operands) {
                        if (op != "torch" && op != "examples" && op != "interp" && op != "notebook") {
                            cl.error = "unknown feature: " + op +
                                       " (expected torch, examples, interp or notebook)";
                            break;
                        }
                    }
                }
            } else if (cl.setup_python) {
                if (cl.setup_list || cl.setup_json)
                    cl.error = "--python cannot be combined with --list or --json";
                else if (!cl.operands.empty())
                    cl.error = "setup --python takes no operands";
            } else if (cl.setup_list) {
                if (!cl.operands.empty())
                    cl.error = "setup --list takes no operands";
            } else if (cl.setup_json && !cl.operands.empty()) {
                cl.error = "setup --json takes no operands";
            } else {
                for (const std::string& op : cl.operands) {
                    if (op != "torch" && op != "examples" && op != "interp" && op != "notebook") {
                        cl.error = "unknown feature: " + op +
                                   " (expected torch, examples, interp or notebook)";
                        break;
                    }
                }
            }
            break;
        case C::Demo:
            if (cl.operands.empty() || cl.operands[0] == "list") {
                if (cl.operands.size() > 1) {
                    cl.error = "demo list takes no operands";
                } else if (cl.demo_accept_license) {
                    cl.error = "--accept-license applies only to demo install and demo update";
                } else if (cl.demo_no_models) {
                    cl.error = "--no-models applies only to demo install and demo update";
                }
            } else if (cl.operands[0] == "install") {
                if (cl.operands.size() != 2) cl.error = "demo install takes one demo id";
            } else if (cl.operands[0] == "update") {
                if (cl.operands.size() > 2) cl.error = "demo update takes at most one demo id";
            } else if (cl.operands[0] == "remove") {
                if (cl.operands.size() != 2) {
                    cl.error = "demo remove takes one demo id";
                } else if (cl.demo_accept_license) {
                    cl.error = "--accept-license applies only to demo install and demo update";
                } else if (cl.demo_no_models) {
                    cl.error = "--no-models applies only to demo install and demo update";
                }
            } else {
                cl.error = "unknown demo action: " + cl.operands[0] +
                           " (expected list, install, update or remove)";
            }
            break;
    }
    if (cl.error.empty() && !cl.instrument_dirs.empty() &&
        (cl.command == C::Check || cl.command == C::Install || cl.command == C::Build ||
         cl.command == C::New || cl.command == C::Info || cl.command == C::Serve ||
         cl.command == C::Setup || cl.command == C::Demo))
        cl.error = "--instruments applies only to starting the app, dev, list and shot";
    if (cl.error.empty() && !shot_options.empty() && cl.command != C::Shot)
        cl.error = shot_options.front() + " applies only to shot";
    if (cl.error.empty() && !serve_options.empty() && cl.command != C::Serve)
        cl.error = serve_options.front() + " applies only to serve";
    if (cl.error.empty() && !setup_options.empty() && cl.command != C::Setup)
        cl.error = setup_options.front() + " applies only to setup";
    if (cl.error.empty() && !demo_options.empty() && cl.command != C::Demo)
        cl.error = demo_options.front() + " applies only to demo";
    if (cl.error.empty() && json_option && cl.command != C::Setup && cl.command != C::Demo &&
        cl.command != C::Help)
        cl.error = "--json applies only to setup and demo";
    const bool api_token_file_given = !cl.api_token_file.empty();
    if (cl.error.empty() && (cl.api || api_port_given || api_token_file_given) && cl.command != C::Run &&
        cl.command != C::Dev && cl.command != C::Shot && cl.command != C::Help)
        cl.error = std::string(cl.api ? "--api" : api_port_given ? "--api-port" : "--api-token-file") +
                   " applies only to starting the app, dev and shot";
    if (cl.error.empty() && api_port_given && !cl.api) cl.error = "--api-port needs --api";
    if (cl.error.empty() && api_token_file_given && !cl.api) cl.error = "--api-token-file needs --api";
    if (cl.error.empty() && cl.hidden && cl.command != C::Run && cl.command != C::Dev &&
        cl.command != C::Help)
        cl.error = "--hidden applies only to starting the app and dev";
    if (cl.error.empty() && cl.headless && cl.command != C::Run && cl.command != C::Dev &&
        cl.command != C::Help)
        cl.error = "--headless applies only to starting the app and dev";
    if (cl.error.empty() && cl.headless && cl.hidden) cl.error = "--hidden needs a window and --headless has none";
    if (cl.error.empty() && cl.headless && !cl.api && cl.command != C::Help) cl.error = "--headless needs --api";
    if (cl.error.empty() && !cl.url.empty() && cl.command != C::Run && cl.command != C::Dev &&
        cl.command != C::Help)
        cl.error = "--url applies only to starting the app and dev";
    if (cl.error.empty() && !cl.workspace.empty() && cl.command != C::Run && cl.command != C::Dev &&
        cl.command != C::Shot && cl.command != C::List && cl.command != C::Help)
        cl.error = "--workspace applies only to starting the app, dev, shot and list";
    if (cl.error.empty() && cl.allow_control && cl.command != C::Serve && cl.command != C::Help) {
        if (cl.command != C::Run && cl.command != C::Dev && cl.command != C::Shot)
            cl.error = "--allow-control applies only to serve, and to the app, dev and shot with --api";
        else if (!cl.api)
            cl.error = "--allow-control needs --api when starting the app, dev or shot";
    }
    return cl;
}

// The builder's workspace folder (src/app/builder/app_session.h):
// --workspace, else CALIPER_WORKSPACE when it is set and not empty, else
// `default_dir`, workspace/ under the app-data folder
// (caliper::default_workspace_dir()). `chosen` is false for the default,
// which the app opens only when something first needs it; a chosen folder is
// opened as soon as the app has drawn its first frame. A relative path is
// taken from the working directory.
struct WorkspaceChoice {
    std::string dir;
    bool chosen = false;
    const char* from = "default";   // "--workspace", "CALIPER_WORKSPACE" or "default"
};

inline WorkspaceChoice workspace_choice(const CommandLine& cl, const char* env,
                                        const std::string& default_dir) {
    WorkspaceChoice w;
    if (!cl.workspace.empty()) {
        w.dir = cl.workspace;
        w.chosen = true;
        w.from = "--workspace";
    } else if (env && *env) {
        w.dir = env;
        w.chosen = true;
        w.from = caliper_env::kWorkspace;
    } else {
        w.dir = default_dir;
    }
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(std::filesystem::path(w.dir), ec);
    if (ec) return w;
    abs = abs.lexically_normal();
    // "work/" is the folder "work": a trailing separator leaves an empty file name.
    if (!abs.has_filename() && abs.has_relative_path()) abs = abs.parent_path();
    w.dir = abs.string();
    return w;
}

// What the subcommands read from the host. main() fills it with the
// executable's own values; a test supplies its own folders.
struct CliContext {
    HostCaps caps;                             // what the host advertises (host_caps())
    std::string sdk_version;                   // host_sdk_version(); "" when unknown
    std::string user_dir;                      // the user instruments folder
    std::string shipped_dir;                   // the instruments shipped with the app
    std::string data_root;                     // <app data>/data, for data-schema stamps
    const char* instrument_path_env = nullptr; // CALIPER_INSTRUMENT_PATH
    std::string hub_file;                      // serve: where producers find the hub ("" none)
    std::string exe_dir;                       // build: the executable's folder, for the SDK search
    // list: the builder's workspace (workspace_choice), whose instruments/ folder
    // holds blueprint-based instruments; "" for none. Only read.
    std::string workspace_dir;
    // setup: runtime folder override for managed Python discovery ("" uses default).
    std::string setup_runtime_dir;
    // demo: catalog file path override ("" uses env/bundle/built-in) and interactive input stream.
    std::string demo_catalog_path;
    std::istream* input = nullptr;
    bool input_is_tty = false;
};

namespace cli_detail {

namespace fs = std::filesystem;

// One file or folder that install places, from the checked folder into the
// user instruments folder. When `dir_entries` is non-empty, `to` is a folder
// assembled inside the hidden temporary directory from each (source, relative
// path) pair before the folder is renamed into `to`.
struct InstallCopy {
    fs::path from;
    fs::path to;
    std::vector<std::pair<fs::path, fs::path>> dir_entries;
};

// Places every copy, all or nothing. Each source is first copied to a
// temporary name beside its destination; only when every copy is staged are
// they renamed into place, in the order given, a destination that exists
// being moved aside first. If a step fails, everything this call placed is
// removed, everything it moved aside is put back, and every temporary is
// removed. `fail_at` makes the rename of that copy fail, for the tests.
bool install_all(const std::vector<InstallCopy>& copies, std::string& error, int fail_at = -1);

} // namespace cli_detail

int run_list(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
int run_check(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
int run_install(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

// ---- caliper new <name> [<dir>] --------------------------------------------

// The names an instrument made by `caliper new` gets from one argument: either a
// short name (`my-viewer`, id `dev.example.my-viewer`) or a full id
// (`com.example.my-viewer`, whose last part is the short name).
struct NewInstrumentNames {
    std::string id;            // com.example.my-viewer
    std::string short_name;    // my-viewer: last segment of id
    std::string stem;          // my_viewer: default folder, target, library, manifest, source
    std::string display;       // My Viewer: manifest name and window title
    std::string class_name;    // MyViewerInstrument
    std::string error;
};

NewInstrumentNames new_instrument_names(const std::string& arg);

// Defined in cli.cpp (embeds examples/hello_world/ via new_template.h).
int run_new(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
            std::ostream& err);

int run_info(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
std::string info_json(const CliContext& ctx);
std::string instruments_json(const InstrumentLoader& loader);
int run_serve(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

// ---- caliper build <folder> ----------------------------------------------------
// CMake against the installed SDK, then check (cli_build.h, cli_build.cpp).
int run_build(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

// ---- caliper setup -------------------------------------------------------------
// Optional Python features in the managed runtime (cli_setup.h, cli_setup.cpp).
int run_setup(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

// ---- caliper demo --------------------------------------------------------------
// Built-in and external demo catalog and environments (cli_demo.h, cli_demo.cpp).
int run_demo(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

// Runs a subcommand that needs no window. Not for Run, Dev or Help, which
// main() handles.
int run_subcommand(const CommandLine& cl, const CliContext& ctx,
                   std::ostream& out, std::ostream& err);

} // namespace caliper_host
