#pragma once
// Generated from registry/cli.toml. Do not edit by hand.

namespace caliper_host {

inline constexpr char kSetupPrefix[] = "caliper setup ";
inline constexpr char kDemoInstallPrefix[] = "caliper demo install ";
inline constexpr char kDemoInstallLabel[] = "Install";
inline constexpr char kDemoUpdatePrefix[] = "caliper demo update ";
inline constexpr char kDemoUpdateLabel[] = "Update";
inline constexpr char kDemoRemovePrefix[] = "caliper demo remove ";
inline constexpr char kDemoRemoveLabel[] = "Remove";

inline constexpr char kUsageText[] =
    "usage: caliper [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden]\n"
    "               [--workspace <dir>]\n"
    "       caliper dev <folder> [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\n"
    "                   [--hidden] [--workspace <dir>]\n"
    "       caliper list [--instruments <dir>]... [--workspace <dir>]\n"
    "       caliper check <folder>\n"
    "       caliper install <folder|manifest>\n"
    "       caliper new <name> [<dir>]\n"
    "       caliper build <folder>\n"
    "       caliper info\n"
    "       caliper shot [--instruments <dir>]... --launch <id> [--size <W>x<H>]\n"
    "                    [--frames <N>] --out <file.png> [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\n"
    "                    [--workspace <dir>]\n"
    "       caliper serve [--port <n>] [--token-file <file>] [--assets <dir>] [--allow-control]\n"
    "       caliper setup [--list] [--json]\n"
    "       caliper setup <feature>...\n"
    "       caliper setup --python\n"
    "       caliper setup --remove <feature>...\n"
    "       caliper demo [list | install <id> | update [<id>] | remove <id>] [--accept-license] [--no-models] [--json]\n"
#ifdef CALIPER_WITH_BUILDER
    "       caliper <group> <verb> [--help] [--input-json <object>] [--async] [--api-token-file <file>]\n"
#endif
    "       caliper --help\n"
    "       --url - reads one stream link from non-interactive stdin.\n";

} // namespace caliper_host
