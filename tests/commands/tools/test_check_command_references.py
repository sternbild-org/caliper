"""Tests for tools/docs/check_command_references.py."""

import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
ROOT = HERE.parent
if str(HERE / "docs") not in sys.path:
    sys.path.insert(0, str(HERE / "docs"))

import check_command_references as chk  # noqa: E402

SCRIPT = HERE / "docs" / "check_command_references.py"

ENV_GEN_H = """\
namespace caliper_env {
inline constexpr char kHubFile[] = "CALIPER_HUB_FILE";
inline constexpr char kSdkDir[] = "CALIPER_SDK_DIR";
inline constexpr char kCmake[] = "CALIPER_CMAKE";
}
"""

VERSIONS_TOML = """\
schema_version = 1

[entries.product]
value = "0.1.0"

[entries.abi_epoch]
value = 4

[entries.sdk_version]
value = "0.3.0"

[entries.libtorch]
value = "2.5.1"
"""

CLI_H = """\
struct CommandLine {
    enum class Command { Run, Help, Dev, List, Check, Install, New, Build, Info, Shot, Serve, Setup, Demo, Session };
    int width = 1600;
    int height = 1000;
    int frames = 60;
};

inline const char* usage_text() {
    return "usage: caliper [--instruments <dir>]...\\n"
           "       caliper list [--instruments <dir>]... [--workspace <dir>]\\n"
           "       caliper check <folder>\\n"
           "       caliper install <folder>\\n"
           "       caliper new <name> [<dir>]\\n"
           "       caliper build <folder>\\n"
           "       caliper info\\n"
           "       caliper shot [--instruments <dir>]... --launch <id> [--size <W>x<H>]\\n"
           "                    [--frames <N>] --out <file.png> [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\\n"
           "                    [--workspace <dir>]\\n"
           "       caliper serve [--port <n>] [--token-file <file>] [--assets <dir>] [--allow-control]\\n"
           "       caliper --help\\n"
           "       --url - reads one stream link from non-interactive stdin.\\n";
}

constexpr int kShotMaxSide = 16384;
constexpr int kDefaultHubPort = 7340;

inline CommandLine parse_command_line(int argc, const char* const* argv) {
    CommandLine cl;
    bool shot_option = false;
    for (const std::string opt : {"--launch", "--size", "--frames", "--out"}) {
        if (opt == "--frames") {
            cl.frames = cli_detail::parse_count(value, 1, 100000);
        } else {
            const int w = cli_detail::parse_count(value.substr(0, x), 1, kShotMaxSide);
            (void)w;
        }
    }
    bool serve_option = false;
    for (const char* opt : {"--port", "--token-file", "--assets"}) {
        if (port > 65535) {
            cl.error = "--port needs a number from 0 to 65535, not " + value;
        }
    }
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

    if (cl.error.empty() && !cl.instrument_dirs.empty() &&
        (cl.command == C::Check || cl.command == C::Install || cl.command == C::Build ||
         cl.command == C::New || cl.command == C::Info || cl.command == C::Serve ||
         cl.command == C::Setup || cl.command == C::Demo))
        cl.error = "--instruments applies only to starting the app, dev, list and shot";
    if (cl.error.empty() && (cl.api || api_port_given || api_token_file_given) && cl.command != C::Run &&
        cl.command != C::Dev && cl.command != C::Shot && cl.command != C::Help)
        cl.error = "--api applies only to starting the app, dev and shot";
    if (cl.error.empty() && cl.hidden && cl.command != C::Run && cl.command != C::Dev &&
        cl.command != C::Help)
        cl.error = "--hidden applies only to starting the app and dev";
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
"""

CLI_CPP = """\
inline bool passes(const InstrumentEntry& a) {
    return a.status == InstrumentStatus::Ready || a.status == InstrumentStatus::Shadowed;
}

void print_entries() {
    auto s = instrument_status_word(a.status);
    auto k = instrument_kind_word(a.manifest.kind);
}

NewInstrumentNames new_instrument_names(const std::string& arg) {
    NewInstrumentNames n;
    n.id = dot == std::string::npos ? "dev.example." + arg : arg;
    bool ok = !n.short_name.empty() && n.short_name.size() <= 64;
    static const char* const kReserved[] = {
        "all", "all_build", "clean", "depend", "edit_cache", "help", "install",
        "list_install_components", "package", "package_source", "preinstall",
        "rebuild_cache", "run_tests", "test", "zero_check"};
    const bool reserved = target.rfind("caliper_", 0) == 0;
    return n;
}

int run_new() {
    const std::pair<std::string, std::string_view> files[] = {
        {"CMakeLists.txt", new_template_cmake()},
        {n.stem + ".caliper.toml", new_template_manifest()},
        {n.stem + ".cpp", new_template_source()},
        {"tests/test_" + n.stem + ".cpp", new_template_test()},
    };
    return 0;
}

int run_info(const CommandLine&, const CliContext& ctx, std::ostream& out, std::ostream&) {
    out << "version " << CALIPER_VERSION_PRODUCT << "\\n";
    out << "host " << ctx.caps.version << "\\n";
    out << "abi_epoch " << ctx.caps.abi_epoch << "\\n";
    out << "sdk " << (ctx.sdk_version.empty() ? "unknown" : ctx.sdk_version) << "\\n";
    out << "libtorch " << (ctx.caps.torch_version.empty() ? "none" : ctx.caps.torch_version) << "\\n";
    out << "ui_stack " << (ctx.caps.ui_stack_hash.empty() ? "none" : ctx.caps.ui_stack_hash) << "\\n";
    for (const std::string& id : ctx.caps.services) out << "service " << id << "\\n";
    return 0;
}
"""

CLI_BUILD_H = """\
inline const char* sdk_config_file() { return "lib/cmake/caliper-sdk/caliper-sdk-config.cmake"; }
"""

CLI_BUILD_CPP = """\
bool holds_sdk(const fs::path& prefix) {
    return fs::is_regular_file(prefix / sdk_config_file());
}
std::string find_cmake_err() {
    return std::string("cmake was not found: install CMake 3.18 or later and put it on PATH, or set ") +
           caliper_env::kCmake + " to its path";
}
int run_build() {
    const std::string cmake = find_cmake(std::getenv(caliper_env::kCmake), std::getenv("PATH"), {}, &why);
    const SdkSearch sdk = find_sdk_prefix(std::getenv(caliper_env::kSdkDir), ctx.exe_dir, std::getenv("HOME"));
    return 0;
}
"""

SHOT_CPP = """\
int run_shot() {
    constexpr int kBlueprintSettle = 10;
    return 0;
}
"""

MAIN_CPP = """\
int main() {
    if (cl.command == Command::Serve) {
        const char* hub_file = std::getenv(caliper_env::kHubFile);
        ctx.hub_file = hub_file && *hub_file ? std::string(hub_file)
                                             : caliper::app_data_path("hub.json");
    }
    return 0;
}
"""

HUB_H = """\
struct HubOptions {
    std::string host = "127.0.0.1";
    std::string stream_path = CALIPER_NET_PATH;
};
"""

HUB_CPP = """\
void end_peers() {
    const auto reason = CALIPER_NET_BYE_SHUTDOWN;
    server.close(id, CALIPER_NET_CLOSE_GOING_AWAY, reason, bytes);
}

std::string random_token() {
    uint8_t b[24];
    return base64url(b, sizeof b);
}

std::string hub_file_text(uint16_t port, const std::string& token, long pid) {
    Json j = Json::object();
    j.set("version", 1);
    j.set("pid", (int64_t)pid);
    j.set("port", (uint64_t)port);
    j.set("token", token);
    j.set("stream_url", "ws://127.0.0.1:" + std::to_string(port) + CALIPER_NET_PATH);
    j.set("url", "http://127.0.0.1:" + std::to_string(port) + "/?" CALIPER_NET_TOKEN_PARAM "=" + token);
    return j.dump() + "\\n";
}
"""

HUB_VIEWER_CPP = """\
void viewer_control() {
    const bool read = ctl.op == CALIPER_NET_OP_INTERPRET && method && method->is_string() &&
        (method->as_string().rfind("feature.",0) == 0 || method->as_string() == "trace.read" ||
         method->as_string() == "trace.status" || method->as_string() == "run.eval");
}
"""

DISCOVERY_POSIX_CPP = """\
bool write_private_file(const std::string& path, const std::string& text, std::string* err) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, 0600);
    return fd >= 0;
}
"""

HOST_VERSION_H = """\
inline constexpr const char* kHostVersionStr = "0.6.0";
"""

ABI_H = """\
#define CALIPER_ABI_EPOCH 4
"""

NEGOTIATION_CPP = """\
const std::set<std::string>& host_service_ids() {
    static const std::set<std::string> ids = {
        CALIPER_UI_V1_1,
        CALIPER_DATA_V1,
        CALIPER_ARTIFACTS_V1,
        CALIPER_LOG_V1,
    };
    return ids;
}
"""

SVC_ARTIFACTS_H = '#define CALIPER_ARTIFACTS_V1 "caliper.artifacts.v1"\n'
SVC_DATA_H = '#define CALIPER_DATA_V1 "caliper.data.v1"\n'
SVC_LOG_H = '#define CALIPER_LOG_V1 "caliper.log.v1"\n'
SVC_UI_V1_1_H = '#define CALIPER_UI_V1_1 "caliper.ui.v1_1"\n'

LOADER_CPP = """\
const char* instrument_status_word(InstrumentStatus s) {
    switch (s) {
        case InstrumentStatus::Ready:       return "READY";
        case InstrumentStatus::Refused:     return "REFUSED";
        case InstrumentStatus::Failed:      return "FAILED";
        case InstrumentStatus::Shadowed:    return "SHADOWED";
    }
    return "UNKNOWN";
}
"""

MANIFEST_CPP = """\
const char* instrument_kind_word(InstrumentKind kind) {
    return kind == InstrumentKind::Blueprint ? "blueprint" : "library";
}
"""

LIVE_NET_H = """\
#define CALIPER_NET_PATH "/v3/stream"
#define CALIPER_NET_CLOSE_GOING_AWAY 1001
#define CALIPER_NET_BYE_SHUTDOWN "shutdown"
#define CALIPER_NET_ERR_FORBIDDEN "forbidden"
#define CALIPER_NET_TOKEN_MIN 22u
#define CALIPER_NET_TOKEN_MAX 128u
"""

EMBED_TEMPLATE_CMAKE = """\
_embed_template_array(_cmake_arr    _cmake_size    "CMakeLists.txt"             kCmake)
_embed_template_array(_manifest_arr _manifest_size "hello_world.caliper.toml"   kManifest)
_embed_template_array(_source_arr   _source_size   "hello_world.cpp"            kSource)
_embed_template_array(_test_arr     _test_size     "tests/test_hello_world.cpp" kTest)
"""

HELLO_MANIFEST = """\
[instrument]
id = "ai.caliperapp.hello-world"
name = "Hello World"
version = "0.1.0"
tag = "Demo"

[services]
required = ["caliper.ui.v1", "caliper.log.v1"]
"""

HELLO_CMAKE = """\
cmake_minimum_required(VERSION 3.18)
"""

INSTRUMENT_DOC = """\
---
kind: reference
---

# Instrument Commands

## `caliper list`

The kind is `library` for a library instrument and `blueprint` for a blueprint instrument.

The status is `READY`, `REFUSED`, `FAILED` or `SHADOWED`.

## `caliper check`

An instrument passes when it is `READY` or `SHADOWED`.

## `caliper install`

Installs local instruments.

## `caliper new`

- A short name has at most 64 characters. The instrument id is `dev.example.<name>`.
- CMake reserves (`all`, `all_build`, `clean`, `depend`, `edit_cache`, `help`, `install`, `list_install_components`, `package`, `package_source`, `preinstall`, `rebuild_cache`, `run_tests`, `test` and `zero_check`). It may not start with `caliper_`.

| File | Contents |
|---|---|
| `CMakeLists.txt` | CMake project file |
| `<stem>.caliper.toml` | Manifest: version `0.1.0`, `tag = "Demo"`, required services `caliper.ui.v1` and `caliper.log.v1` |
| `<stem>.cpp` | Source file |
| `tests/test_<stem>.cpp` | Doctest file |

## `caliper build`

Finds `lib/cmake/caliper-sdk/caliper-sdk-config.cmake` via `CALIPER_SDK_DIR` and runs `CALIPER_CMAKE`.

- No cmake is found (`caliper: cmake was not found: install CMake 3.18 or later and put it on PATH, or set CALIPER_CMAKE to its path`).

## `caliper info`

Undefined values print `unknown` and `none`:

```text
version 0.1.0
host 0.6.0
abi_epoch 4
sdk 0.3.0
libtorch 2.5.1
ui_stack 03c557182adc5cd9
service caliper.artifacts.v1
service caliper.data.v1
...
service caliper.ui.v1_1
```
"""

SHOT_SERVE_DOC = """\
---
kind: reference
---

# Shot and Serve Commands

## `caliper shot`

| Option | Meaning |
|---|---|
| `--launch <id>` | Instrument id to launch. |
| `--out <file.png>` | Output PNG path. |
| `--size <W>x<H>` | Each side from 1 to 16384. The default is `1600x1000`. |
| `--frames <N>` | Frame count from 1 to 100000. The default is 60. |
| `--instruments <dir>` | Development folder. |
| `--workspace <dir>` | Workspace folder. |
| `--api` | Serves Caliper API. |
| `--api-port <n>` | Caliper API port. |
| `--api-token-file <file>` | Access token file. |
| `--allow-control` | Forward controls. |

Then it draws at least 10 more frames to fit plots.

## `caliper serve`

The hub listens on 127.0.0.1 only.

| Option | Meaning |
|---|---|
| `--port <n>` | Listen port, 0 to 65535. The default is 7340. |
| `--token-file <file>` | Access token of 22 to 128 characters. |
| `--assets <dir>` | Assets folder. |
| `--allow-control` | Allows `feature.*`, `trace.read`, `trace.status` and `run.eval`, refuses others with `forbidden`. |

Without `--token-file`, the hub makes a random token of 32 characters (24 random bytes) for this run.

```text
viewers   http://127.0.0.1:7340/?token=<token>
producers ws://127.0.0.1:7340/v3/stream (address and token in <hub file>)
```

It is `hub.json` or `CALIPER_HUB_FILE` with mode `0600`:

| Key | Value |
|---|---|
| `version` | 1 |
| `pid` | Hub process id |
| `port` | Hub port |
| `token` | Access token |
| `stream_url` | `ws://127.0.0.1:<port>/v3/stream` |
| `url` | Viewer link |

The hub sends BYE `shutdown`, closes them with code 1001, and exits with 0.
"""


class SyntheticRepo:
    """Minimal temporary repository matching every source file that the checker reads."""

    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        files = {
            chk.ENV_GEN_H_REL: ENV_GEN_H,
            chk.VERSIONS_TOML_REL: VERSIONS_TOML,
            chk.CLI_H_REL: CLI_H,
            chk.CLI_CPP_REL: CLI_CPP,
            chk.CLI_BUILD_H_REL: CLI_BUILD_H,
            chk.CLI_BUILD_CPP_REL: CLI_BUILD_CPP,
            chk.SHOT_CPP_REL: SHOT_CPP,
            chk.MAIN_CPP_REL: MAIN_CPP,
            chk.HUB_H_REL: HUB_H,
            chk.HUB_CPP_REL: HUB_CPP,
            chk.HUB_VIEWER_CPP_REL: HUB_VIEWER_CPP,
            chk.DISCOVERY_POSIX_REL: DISCOVERY_POSIX_CPP,
            chk.HOST_VERSION_H_REL: HOST_VERSION_H,
            chk.ABI_H_REL: ABI_H,
            chk.NEGOTIATION_CPP_REL: NEGOTIATION_CPP,
            f"{chk.SERVICES_DIR_REL}/artifacts_v1.h": SVC_ARTIFACTS_H,
            f"{chk.SERVICES_DIR_REL}/data_v1.h": SVC_DATA_H,
            f"{chk.SERVICES_DIR_REL}/log_v1.h": SVC_LOG_H,
            f"{chk.SERVICES_DIR_REL}/ui_v1_1.h": SVC_UI_V1_1_H,
            chk.LOADER_CPP_REL: LOADER_CPP,
            chk.MANIFEST_CPP_REL: MANIFEST_CPP,
            chk.LIVE_NET_H_REL: LIVE_NET_H,
            chk.EMBED_TEMPLATE_CMAKE_REL: EMBED_TEMPLATE_CMAKE,
            chk.HELLO_MANIFEST_REL: HELLO_MANIFEST,
            chk.HELLO_CMAKE_REL: HELLO_CMAKE,
            chk.INSTRUMENT_DOC_REL: INSTRUMENT_DOC,
            chk.SHOT_SERVE_DOC_REL: SHOT_SERVE_DOC,
        }
        for rel, text in files.items():
            self.write(rel, text)

    def write(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def edit(self, rel: str, old: str, new: str) -> None:
        path = self.root / rel
        text = path.read_text(encoding="utf-8")
        if old not in text:
            raise AssertionError(f"{old!r} not found in {rel}")
        path.write_text(text.replace(old, new, 1), encoding="utf-8", newline="\n")

    def run_cli(self, *extra_args: str) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = chk.main(["--root", str(self.root), *extra_args])
        return code, out.getvalue(), err.getvalue()

    def close(self) -> None:
        self.tmp.cleanup()


class CommandReferencesCheckTest(unittest.TestCase):
    def setUp(self) -> None:
        self.repo = SyntheticRepo()

    def tearDown(self) -> None:
        self.repo.close()

    def test_synthetic_repo_passes_default_and_check_flag(self) -> None:
        code_default, out_default, err_default = self.repo.run_cli()
        self.assertEqual(code_default, 0, out_default + err_default)
        self.assertEqual(err_default, "")
        self.assertIn("Command references verified", out_default)

        code_flag, out_flag, err_flag = self.repo.run_cli("--check")
        self.assertEqual(code_flag, 0, out_flag + err_flag)
        self.assertEqual(err_flag, "")

        proc = subprocess.run(
            [sys.executable, str(SCRIPT), "--root", str(self.repo.root), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_kreserved_drift_exits_one(self) -> None:
        self.repo.edit(chk.CLI_CPP_REL, '"zero_check"}', '"zero_check", "extra_target"}')
        code, out, err = self.repo.run_cli("--check")
        self.assertEqual(code, 1)
        self.assertEqual(err, "")
        self.assertIn(f"{chk.INSTRUMENT_DOC_REL}:", out)
        self.assertIn("extra_target", out)
        self.assertIn("1 problem(s) in command references", out)

    def test_host_version_and_abi_epoch_drift_exit_one(self) -> None:
        self.repo.edit(chk.HOST_VERSION_H_REL, '"0.6.0"', '"0.7.0"')
        self.repo.edit(chk.ABI_H_REL, "CALIPER_ABI_EPOCH 4", "CALIPER_ABI_EPOCH 5")
        self.repo.edit(chk.VERSIONS_TOML_REL, "value = 4", "value = 5")
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn("0.7.0", out)
        self.assertIn("abi_epoch", out)

    def test_service_list_drift_exits_one(self) -> None:
        self.repo.write(f"{chk.SERVICES_DIR_REL}/zzz_v1.h", '#define CALIPER_ZZZ_V1 "caliper.zzz.v1"\n')
        self.repo.edit(chk.NEGOTIATION_CPP_REL, "CALIPER_LOG_V1,", "CALIPER_LOG_V1,\n        CALIPER_ZZZ_V1,")
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn("caliper.zzz.v1", out)

    def test_template_manifest_and_cmake_version_drift_exit_one(self) -> None:
        self.repo.edit(chk.HELLO_MANIFEST_REL, 'tag = "Demo"', 'tag = "Sample"')
        self.repo.edit(chk.CLI_BUILD_CPP_REL, "CMake 3.18 or later", "CMake 3.20 or later")
        self.repo.edit(chk.HELLO_CMAKE_REL, "VERSION 3.18", "VERSION 3.20")
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn("Sample", out)
        self.assertIn("3.20", out)

    def test_shot_option_default_and_bound_drift_exit_one(self) -> None:
        self.repo.edit(chk.CLI_H_REL, '"--out"}', '"--out", "--extra-shot"}')
        self.repo.edit(chk.CLI_H_REL, "--out <file.png>", "--out <file.png> [--extra-shot]")
        self.repo.edit(chk.CLI_H_REL, "int width = 1600;", "int width = 1920;")
        self.repo.edit(chk.CLI_H_REL, "kShotMaxSide = 16384;", "kShotMaxSide = 8192;")
        self.repo.edit(chk.CLI_H_REL, "int frames = 60;", "int frames = 30;")
        self.repo.edit(chk.SHOT_CPP_REL, "kBlueprintSettle = 10;", "kBlueprintSettle = 12;")
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn(f"{chk.SHOT_SERVE_DOC_REL}:", out)
        self.assertIn("--extra-shot", out)
        self.assertIn("1920x1000", out)
        self.assertIn("1..8192", out)
        self.assertIn("expected 30", out)
        self.assertIn("expected 12", out)

    def test_serve_port_and_hub_json_key_drift_exit_one(self) -> None:
        self.repo.edit(chk.CLI_H_REL, "kDefaultHubPort = 7340;", "kDefaultHubPort = 7399;")
        self.repo.edit(chk.HUB_CPP_REL, 'j.set("url",', 'j.set("extra_key", 1);\n    j.set("url",')
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn("7399", out)
        self.assertIn("extra_key", out)

    def test_serve_exemptions_and_close_code_drift_exit_one(self) -> None:
        self.repo.edit(
            chk.HUB_VIEWER_CPP_REL,
            '== "run.eval"',
            '== "run.eval" || method->as_string() == "run.extra"',
        )
        self.repo.edit(chk.LIVE_NET_H_REL, "CALIPER_NET_CLOSE_GOING_AWAY 1001", "CALIPER_NET_CLOSE_GOING_AWAY 1002")
        code, out, _ = self.repo.run_cli()
        self.assertEqual(code, 1)
        self.assertIn("run.extra", out)
        self.assertIn("1002", out)

    def test_invalid_root_and_missing_source_exit_two(self) -> None:
        missing_root = self.repo.root / "does_not_exist"
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = chk.main(["--root", str(missing_root)])
        self.assertEqual(code, 2)
        self.assertIn("error:", err.getvalue())

        (self.repo.root / chk.CLI_H_REL).unlink()
        code2, _, err2 = self.repo.run_cli()
        self.assertEqual(code2, 2)
        self.assertIn("missing required file", err2)

    def test_repository_root_passes(self) -> None:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = chk.main(["--root", str(ROOT), "--check"])
        self.assertEqual(code, 0, out.getvalue() + err.getvalue())


if __name__ == "__main__":
    unittest.main()
