"""Unit tests for tools/docs/generate_cli_reference.py."""

import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "docs") not in sys.path:
    sys.path.insert(0, str(HERE / "docs"))

import generate_cli_reference as gen_cli  # noqa: E402

SYNTHETIC_CLI_H = """\
#pragma once
namespace caliper_host {
inline const char* usage_text() {
    return "usage: caliper [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden]\\n"
           "               [--workspace <dir>]\\n"
           "       caliper dev <folder> [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]]\\n"
           "                   [--hidden] [--workspace <dir>]\\n"
           "       caliper setup [<feature>...] [--list] [--python] [--json]\\n"
           "       caliper setup --remove <feature>...\\n"
           "       caliper demo [list | install <id> | update [<id>] | remove <id>] [--accept-license] [--no-models] [--json]\\n"
#ifdef CALIPER_WITH_BUILDER
           "       caliper <group> <verb> [--help] [--input-json <object>] [--async] [--api-token-file <file>]\\n"
#endif
           "       caliper --help\\n"
           "       --url - reads one stream link from non-interactive stdin.\\n";
}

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

inline CommandLine parse_command_line(int argc, const char* const* argv) {
    using C = CommandLine::Command;
    CommandLine cl;
    const std::string kInstruments = "--instruments";
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--help" || arg == "-h") return cl;
        for (const std::string opt : {"--launch", "--size", "--frames", "--out"}) {
            shot_options.push_back(opt);
        }
        if (arg == "--allow-control") cl.allow_control = true;
        if (arg == "--hidden") cl.hidden = true;
        if (arg == "--url") cl.url = "x";
        if (arg == "--workspace") cl.workspace = "x";
        if (arg == "--api") cl.api = true;
        if (arg == "--api-port") {
            cl.api_port = cli_detail::parse_count(value, 0, 65535);
        }
        if (arg == "--api-token-file") cl.api_token_file = "x";
        for (const char* opt : {"--port", "--token-file", "--assets"}) {
            serve_options.push_back(opt);
        }
        if (arg == "--json") json_option = true;
        for (const char* opt : {"--list", "--python", "--remove"}) {
            setup_options.push_back(opt);
        }
        for (const char* opt : {"--accept-license", "--no-models"}) {
            demo_options.push_back(opt);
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
    }
    if (json_option) {
        if (cl.command == C::Setup) cl.setup_json = true;
        else if (cl.command == C::Demo) cl.demo_json = true;
    }
    switch (cl.command) {
        case C::Demo:
            if (cl.operands.empty() || cl.operands[0] == "list") {
            } else if (cl.operands[0] == "install") {
            } else if (cl.operands[0] == "update") {
            } else if (cl.operands[0] == "remove") {
            }
            break;
        default:
            break;
    }
    if (!cl.api) cl.error = "--api-port needs --api";
    if (!cl.api) cl.error = "--api-token-file needs --api";
    if (!cl.api) cl.error = "--allow-control needs --api when starting the app, dev or shot";
    return cl;
}
}
"""

SYNTHETIC_CLI_SETUP_CPP = """\
namespace caliper_host {
const std::vector<SetupFeatureSpec>& setup_features() {
    static const std::vector<SetupFeatureSpec> kFeatures = {
        {"torch", "PyTorch", "PyTorch support", {"torch"}, {"torch"}, {"torch"}},
        {"examples", "Examples", "Example support", {"torch"}, {"torch"}, {"torch"}},
        {"interp", "Interpretability", "Interp support", {"torch"}, {"torch"}, {"torch"}},
        {"notebook", "Notebook Widgets", "Notebook support", {"anywidget"}, {"anywidget"}, {"anywidget"}},
    };
    return kFeatures;
}
}
"""

SYNTHETIC_CLI_DEMO_CPP = """\
namespace caliper_host {
bool write_demo_env_and_receipt(const fs::path& demo_dir,
                                const DemoSpec& demo,
                                const std::string& installed_commit,
                                const std::vector<std::string>& accepted_licenses,
                                bool models_downloaded,
                                std::string* error) {
    const fs::path hf_home = demo_dir / "models" / "hf";
    const fs::path torch_home = demo_dir / "models" / "torch";
    const fs::path venv_dir = demo_dir / "venv";
    if (!write_file_atomic(demo_dir / "env.sh", "", error)) return false;
    return write_file_atomic(demo_dir / "demo.json", "{}\\n", error);
}
void load_catalog() {
    (void)std::getenv(caliper_env::kDemoCatalog);
}
}
"""

SYNTHETIC_CLI_COMMANDS_CPP = """\
namespace caliper_host {
std::string arguments(const std::vector<std::string>& words) {
    for (std::size_t i = 2; i < words.size(); ++i) {
        const auto& flag = words[i];
        if (flag == "--async") continue;
        if (flag == "--api-token-file") continue;
        if (flag == "--input-json") continue;
    }
    return {};
}
int run_command(const std::vector<std::string>& words) {
    if (words.size() == 1 || words[1] == "--help") return 0;
    if (words.size() == 3 && words[2] == "--help") return 0;
    return 0;
}
}
"""

SYNTHETIC_MAIN_CPP = """\
int main(int argc, char** argv) {
    if (argc < 0) return 2;
    (void)std::getenv(caliper_env::kApiToken);
    (void)std::getenv(caliper_env::kInstrumentPath);
    (void)std::getenv(caliper_env::kWorkspace);
    (void)std::getenv(caliper_env::kHubFile);
    (void)std::getenv(caliper_env::kHidden);
    if (argc == 99) return 1;
    return 0;
}
"""

SYNTHETIC_API_SERVER_H = """\
namespace caliper_api {
constexpr uint16_t kDefaultPort = 7341;
}
"""

SYNTHETIC_ENV_GEN_H = """\
#pragma once
namespace caliper_env {
inline constexpr char kApiToken[] = "CALIPER_API_TOKEN";
inline constexpr char kApi[] = "CALIPER_API";
inline constexpr char kDataDir[] = "CALIPER_DATA_DIR";
inline constexpr char kDemoCatalog[] = "CALIPER_DEMO_CATALOG";
inline constexpr char kHidden[] = "CALIPER_HIDDEN";
inline constexpr char kHubFile[] = "CALIPER_HUB_FILE";
inline constexpr char kInstrumentPath[] = "CALIPER_INSTRUMENT_PATH";
inline constexpr char kWorkspace[] = "CALIPER_WORKSPACE";
inline constexpr char kExtraOpt[] = "CALIPER_EXTRA_OPT";
}
"""

SYNTHETIC_COMMANDS_TOML = """\
schema_version = 1

[[commands]]
name = "instrument.list"
brief = "List workspace instruments."
"""

SYNTHETIC_ENV_TOML = """\
schema_version = 1

[entries.CALIPER_API_TOKEN]
type = "string"
status = "active"

[entries.CALIPER_API]
type = "bool"
status = "active"

[entries.CALIPER_DATA_DIR]
type = "path"
status = "active"

[entries.CALIPER_DEMO_CATALOG]
type = "path"
status = "active"

[entries.CALIPER_HIDDEN]
type = "bool"
status = "active"

[entries.CALIPER_HUB_FILE]
type = "path"
status = "active"

[entries.CALIPER_INSTRUMENT_PATH]
type = "path_list"
status = "active"

[entries.CALIPER_WORKSPACE]
type = "path"
status = "active"

[entries.CALIPER_EXTRA_OPT]
type = "string"
status = "active"
"""

SYNTHETIC_CLI_MD = """\
# Caliper CLI

<!-- BEGIN generated cli usage -->
stale usage block
<!-- END generated cli usage -->

## App Startup

Startup accepts `--instruments <dir>`, `--url <link>`, `--hidden`, and `--workspace <dir>`.

### Caliper API

| Option | Meaning |
|---|---|
| `--api` | Serve Caliper API. |
| `--api-port <n>` | The port, from 0 to 65535. The default is 7341, and 0 takes any free port. |
| `--api-token-file <file>` | Read your access token from `<file>` using the rules of `caliper serve --token-file`. |
| `--allow-control` | Forward viewer controls as `caliper serve --allow-control` does. |

## Subcommands

### `caliper setup`

| Option | Meaning |
|---|---|
| `--list` | Prints status. |
| `--python` | Prints Python path. |
| `--json` | Prints JSON output. |
| `--remove` | Removes features. |

Pass feature names (`torch`, `examples`, `interp`, or `notebook`) to install optional stacks.

### `caliper demo`

| Command | Meaning |
|---|---|
| `caliper demo [list] [--json]` | Lists demos. |
| `caliper demo install <id> [--accept-license] [--no-models] [--json]` | Installs a demo. |
| `caliper demo remove <id> [--json]` | Removes a demo. |
| `caliper demo update [<id>] [--accept-license] [--no-models] [--json]` | Updates demos. |

| Option | Meaning |
|---|---|
| `--accept-license` | Accepts licenses without a prompt. |
| `--no-models` | Skips model downloads. |
| `--json` | Prints JSON output. |

Demo folders contain `venv/`, `models/hf`, `models/torch`, `env.sh`, and `demo.json`.

## Session Commands

Use `caliper <group> --help`, `caliper <group> <verb> --help`, `caliper instrument list`, and `instrument.list`.
Flags use `--name value`, `--name`, `--no-name`, `--input-json`, `--api-token-file`, and `--async`.
Caliper CLI reads `api.json`.

## Exit Codes

| Code | Meaning |
|---|---|
| 0 | Success. |
| 1 | Command failure. |
| 2 | Usage error. |

## Windows Limits

The Windows build refuses `caliper serve`, `caliper build`, `caliper setup`, `caliper demo`, `--api`, and `--url` before startup.

## Environment Variables

| Variable | Effect |
|---|---|
| `CALIPER_INSTRUMENT_PATH` | Extra instrument folders. |
| `CALIPER_DATA_DIR` | App-data folder. |
| `CALIPER_DEMO_CATALOG` | Demo catalog override. |
| `CALIPER_HUB_FILE` | Hub file path. |
| `CALIPER_API_TOKEN` | Access token for session commands. |
| `CALIPER_API` | Enables Caliper API. |
| `CALIPER_HIDDEN` | Enables hidden window mode. |
| `CALIPER_WORKSPACE` | Workspace folder. |
"""


class CliReferenceGeneratorTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self._write(gen_cli.CLI_H_REL, SYNTHETIC_CLI_H)
        self._write(gen_cli.CLI_SETUP_CPP_REL, SYNTHETIC_CLI_SETUP_CPP)
        self._write(gen_cli.CLI_DEMO_CPP_REL, SYNTHETIC_CLI_DEMO_CPP)
        self._write(gen_cli.CLI_COMMANDS_CPP_REL, SYNTHETIC_CLI_COMMANDS_CPP)
        self._write(gen_cli.MAIN_CPP_REL, SYNTHETIC_MAIN_CPP)
        self._write(gen_cli.API_SERVER_H_REL, SYNTHETIC_API_SERVER_H)
        self._write(gen_cli.ENV_GEN_H_REL, SYNTHETIC_ENV_GEN_H)
        self._write(gen_cli.COMMANDS_TOML_REL, SYNTHETIC_COMMANDS_TOML)
        self._write(gen_cli.ENV_TOML_REL, SYNTHETIC_ENV_TOML)
        self._write(gen_cli.CLI_DOC_REL, SYNTHETIC_CLI_MD)

    def _write(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def _run_main(self, *extra_args: str) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = gen_cli.main(["--root", str(self.root), *extra_args])
        return code, out.getvalue(), err.getvalue()

    def test_write_check_and_idempotence(self) -> None:
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("generated cli usage block is out of date", out)

        code, out, _ = self._run_main("--write")
        self.assertEqual(code, 0, out)
        doc_after_first = (self.root / gen_cli.CLI_DOC_REL).read_text(encoding="utf-8")
        self.assertIn("```text\nusage: caliper ", doc_after_first)
        self.assertIn("caliper <group> <verb>", doc_after_first)
        self.assertNotIn("#ifdef", doc_after_first)
        self.assertIn("--url - reads one stream link from non-interactive stdin.", doc_after_first)

        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 0, out)

        code, out, _ = self._run_main()
        self.assertEqual(code, 0, out)

        code, out, _ = self._run_main("--write")
        self.assertEqual(code, 0, out)
        self.assertIn("already up to date", out)
        doc_after_second = (self.root / gen_cli.CLI_DOC_REL).read_text(encoding="utf-8")
        self.assertEqual(doc_after_first, doc_after_second)

    def test_usage_text_change_fails_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)
        mutated = SYNTHETIC_CLI_H.replace("caliper --help\\n", "caliper --help-all\\n")
        self._write(gen_cli.CLI_H_REL, mutated)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("generated cli usage block is out of date", out)

    def test_windows_unavailable_drift_fails_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)
        added = SYNTHETIC_CLI_H.replace(
            'if (cl.command == C::Demo) return "caliper demo";',
            'if (cl.command == C::Demo) return "caliper demo";\n    if (cl.command == C::Shot) return "caliper shot";',
        )
        self._write(gen_cli.CLI_H_REL, added)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`caliper shot`", out)

        removed = SYNTHETIC_CLI_H.replace('if (cl.command == C::Demo) return "caliper demo";\n', "")
        self._write(gen_cli.CLI_H_REL, removed)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`caliper demo`", out)

    def test_cli_option_add_and_remove_fail_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)

        added_top = SYNTHETIC_CLI_H.replace(
            'if (arg == "--hidden") cl.hidden = true;',
            'if (arg == "--hidden") cl.hidden = true;\n        if (arg == "--trace") cl.hidden = true;',
        )
        self._write(gen_cli.CLI_H_REL, added_top)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`--trace`", out)

        removed_top = SYNTHETIC_CLI_H.replace('if (arg == "--hidden") cl.hidden = true;\n', "")
        self._write(gen_cli.CLI_H_REL, removed_top)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`--hidden`", out)

        changed_bounds = SYNTHETIC_CLI_H.replace("parse_count(value, 0, 65535)", "parse_count(value, 1, 65535)")
        self._write(gen_cli.CLI_H_REL, changed_bounds)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("--api-port", out)

        self._write(gen_cli.CLI_H_REL, SYNTHETIC_CLI_H)
        self._write(gen_cli.API_SERVER_H_REL, "namespace caliper_api { constexpr uint16_t kDefaultPort = 8080; }\n")
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("8080", out)

    def test_setup_feature_drift_fails_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)
        added_feat = SYNTHETIC_CLI_SETUP_CPP.replace(
            '{"notebook", "Notebook Widgets", "Notebook support", {"anywidget"}, {"anywidget"}, {"anywidget"}},',
            '{"notebook", "Notebook Widgets", "Notebook support", {"anywidget"}, {"anywidget"}, {"anywidget"}},\n'
            '        {"cuda", "CUDA", "CUDA support", {"torch"}, {"torch"}, {"torch"}},',
        )
        self._write(gen_cli.CLI_SETUP_CPP_REL, added_feat)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`cuda`", out)

        removed_feat = SYNTHETIC_CLI_SETUP_CPP.replace(
            '        {"notebook", "Notebook Widgets", "Notebook support", {"anywidget"}, {"anywidget"}, {"anywidget"}},\n',
            "",
        )
        self._write(gen_cli.CLI_SETUP_CPP_REL, removed_feat)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`notebook`", out)

    def test_env_var_drift_fails_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)
        extra_read = SYNTHETIC_MAIN_CPP.replace(
            "(void)std::getenv(caliper_env::kHidden);",
            "(void)std::getenv(caliper_env::kHidden);\n    (void)std::getenv(caliper_env::kExtraOpt);",
        )
        self._write(gen_cli.MAIN_CPP_REL, extra_read)
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`CALIPER_EXTRA_OPT`", out)

        self._write(gen_cli.MAIN_CPP_REL, SYNTHETIC_MAIN_CPP)
        doc_text = (self.root / gen_cli.CLI_DOC_REL).read_text(encoding="utf-8")
        self._write(
            gen_cli.CLI_DOC_REL,
            doc_text + "| `CALIPER_UNREGISTERED` | Unknown variable. |\n",
        )
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`CALIPER_UNREGISTERED`", out)

    def test_demo_session_and_exit_code_drift_fail_check(self) -> None:
        self.assertEqual(self._run_main("--write")[0], 0)
        doc_valid = (self.root / gen_cli.CLI_DOC_REL).read_text(encoding="utf-8")

        self._write(
            gen_cli.CLI_DEMO_CPP_REL,
            SYNTHETIC_CLI_DEMO_CPP.replace('"demo.json"', '"receipt.json"'),
        )
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`receipt.json`", out)
        self._write(gen_cli.CLI_DEMO_CPP_REL, SYNTHETIC_CLI_DEMO_CPP)

        self._write(
            gen_cli.CLI_COMMANDS_CPP_REL,
            SYNTHETIC_CLI_COMMANDS_CPP.replace(
                'if (flag == "--async") continue;',
                'if (flag == "--async") continue;\n        if (flag == "--quiet") continue;',
            ),
        )
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`--quiet`", out)
        self._write(gen_cli.CLI_COMMANDS_CPP_REL, SYNTHETIC_CLI_COMMANDS_CPP)

        self._write(
            gen_cli.CLI_DOC_REL,
            doc_valid.replace("`instrument.list`", "`instrument.missing`"),
        )
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("`instrument.missing`", out)

        self._write(
            gen_cli.CLI_DOC_REL,
            doc_valid.replace("| 2 | Usage error. |\n", ""),
        )
        code, out, _ = self._run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("Exit Codes table", out)

    def test_malformed_markers_and_invalid_root_exit_two(self) -> None:
        self._write(gen_cli.CLI_DOC_REL, "# Caliper CLI\nno markers here\n")
        code, _, err = self._run_main("--check")
        self.assertEqual(code, 2)
        self.assertIn("missing markers", err)

        duplicated = SYNTHETIC_CLI_MD + "\n" + gen_cli.USAGE_BEGIN_MARKER + "\n"
        self._write(gen_cli.CLI_DOC_REL, duplicated)
        code, _, err = self._run_main("--check")
        self.assertEqual(code, 2)
        self.assertIn("duplicated markers", err)

        inline_markers = f"# Caliper CLI\n{gen_cli.USAGE_BEGIN_MARKER}{gen_cli.USAGE_END_MARKER}\n"
        self._write(gen_cli.CLI_DOC_REL, inline_markers)
        code, _, err = self._run_main("--check")
        self.assertEqual(code, 2)
        self.assertIn("newline", err)

        (self.root / gen_cli.CLI_H_REL).unlink()
        code, _, err = self._run_main("--check")
        self.assertEqual(code, 2)
        self.assertIn("does not exist", err)

        out = io.StringIO()
        err = io.StringIO()
        missing_root = self.root / "does-not-exist"
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = gen_cli.main(["--root", str(missing_root), "--check"])
        self.assertEqual(code, 2)
        self.assertIn("not a directory", err.getvalue())

    def test_subprocess_cli_on_synthetic_and_repo_root(self) -> None:
        script = str(HERE / "docs" / "generate_cli_reference.py")
        write_proc = subprocess.run(
            [sys.executable, script, "--root", str(self.root), "--write"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(write_proc.returncode, 0, write_proc.stdout + write_proc.stderr)

        check_proc = subprocess.run(
            [sys.executable, script, "--root", str(self.root), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(check_proc.returncode, 0, check_proc.stdout + check_proc.stderr)

        bad_proc = subprocess.run(
            [sys.executable, script, "--root", str(self.root / "missing"), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(bad_proc.returncode, 2, bad_proc.stdout + bad_proc.stderr)

        repo_proc = subprocess.run(
            [sys.executable, script, "--root", str(HERE.parent), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(repo_proc.returncode, 0, repo_proc.stdout + repo_proc.stderr)


if __name__ == "__main__":
    unittest.main()
