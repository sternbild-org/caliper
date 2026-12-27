"""Unit tests for tools/docs/check_refusal_messages_reference.py."""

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

import check_refusal_messages_reference as checker  # noqa: E402

SYNTHETIC_DOC = """\
# Refusal Messages

Caliper App validates manifests against Instrument ABI (epoch 4).

## Negotiation Refusals

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| `Built for ABI epoch {instrument_epoch}; this host speaks {host_epoch} — check for an instrument update.` | Epoch mismatch. | Update the instrument. |
| `Built against libtorch {instrument_torch}; this host provides no libtorch.` | Libtorch absent. | Use a build with libtorch. |
| `app.instrument_process_service: Requires a capability this host doesn't have: {service_id}.` | Unknown service. | Remove the service id. |

Host compatibility versions are semver strings such as `0.6.0`. Caliper stores the stamp in `.caliper-data.toml`.

## Loader Statuses

On Windows after a signal, Caliper App shows `restart Caliper to reload`. A shadowed copy shows `Version {version} in {folder} is used instead.`

### Failed Messages

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| _(manifest parser text, passed through verbatim)_ | Invalid manifest. | Fix the manifest. |
| `manifest missing [instrument] table` | Missing table. | Add the table. |
| `instrument.id is not a valid instrument id (lowercase reverse-DNS, [a-z0-9.-]): {id}` | Invalid id. | Fix the id. |
| `instrument.kind is not "library" or "blueprint": {word}` | Unknown kind. | Use library or blueprint. |
| `missing export caliper_instrument_descriptor` | Missing symbol. | Export the descriptor. |
| `could not lock the data schema in {data_dir}` | Lock failed. | Check permissions. |

### Quarantined Messages

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| `crashed in create(): {fault}` | Fault in create. | Fix constructor. |
| `crashed in background job "{label}": {fault}` | Fault in job. | Fix job function. |

Faults include `SIGSEGV (invalid memory access)`, `SIGBUS (bad memory alignment/mapping)`, `SIGFPE (arithmetic fault)`, `SIGILL (illegal instruction)`, `signal`, `SEH exception 0x%08lX`, `C++ exception: <what()>`, and `C++ exception (non-std type)`.

### Process Messages

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| `{reason}` | Renderer failed. | Fix renderer cause. |
| `Instrument process exited ({status}).` | Process exited. | Select Restart. |
| `Waiting for instrument cleanup.` | Cleanup active after `app.stop_instrument`. | Wait for cleanup. |
| `A job of the previous instance still runs.` | Job still active. | Wait and retry. |
| `The previous instrument is still closing.` | Returns HTTP 409 with `app.launch_refused`. | Retry after close. |

## Blueprint-Based Instruments

### Blueprint Refusals

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| `Requires host compatibility version {min_host} or newer; this Caliper App has {host_version}.` | Old host version. | Update Caliper App. |
| `Requires the blueprint runtime, which this build of Caliper does not have.` | Builder absent. Caliper App reads (`4`) via `caliper_blueprint = 4`. | Use builder build. |

### Blueprint Failures

| Message template | When it fires | What to do |
|------------------|---------------|------------|
| `blueprint file {blueprint} could not be read` | Read failed. | Check permissions. |
| `blueprint file {blueprint} has no line caliper_blueprint = <version> before its first table` | Missing header. | Add version line. |
| `{blueprint}:{line}:{column}: {code}: {message}` | Validation failed, such as `blueprint.unknown_source`. | Fix blueprint. |

Caliper App reads version `4`. Direct launch sets `An instrument written as a blueprint opens as a page, which this version of Caliper does not draw yet.`

## Renderer Refusals

### Renderer Selection

| Condition | Message After the Prefix |
|---|---|
| Explicit mismatch | `requested renderer not available on this platform` |
| Linux GL | `CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it to use Vulkan on Linux` |
| Other GL | `CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it, and Caliper draws with Metal on macOS and Vulkan on Windows` |
| No backend | `this platform has no renderer: Caliper draws with Metal on macOS and Vulkan on Windows` |

### Renderer Startup

| Entry Point | Message Template |
|---|---|
| Caliper App on Linux | `caliper: the Vulkan renderer could not start ({reason})` |
| `caliper shot` on Linux | `caliper: shot cannot draw offscreen: the Vulkan renderer could not start ({reason})` |
| Caliper C++ on macOS or Windows | `attach_canvas: the {renderer} renderer could not start ({reason}), and there is no fallback renderer until the WebGPU fallback through Dawn lands` |

Examples include `no Metal device`, `no Vulkan loader`, `no Vulkan device with a graphics queue`, `ImGui's Metal backend did not start`, and `GLFW could not create a window`.

### Linux Vulkan Examples

```text
attach_canvas: the Vulkan renderer could not start (CALIPER_TEST_RENDERER_FAIL=1 made its start fail)
```

```text
caliper_core_create: CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it to use Vulkan on Linux
```
"""

SYNTHETIC_FILES: dict[str, str] = {
    "docs/reference/refusal-messages.md": SYNTHETIC_DOC,
    "sdk/instrument/include/caliper/abi.h": (
        '#define CALIPER_ABI_EPOCH 4\n'
        '#define CALIPER_DESCRIPTOR_SYMBOL "caliper_instrument_descriptor"\n'
    ),
    "src/runtime/instrument_host/host_version.h": (
        'inline constexpr const char* kHostVersionStr = "0.6.0";\n'
    ),
    "src/protocol/env_gen.h": (
        'inline constexpr char kRenderer[] = "CALIPER_RENDERER";\n'
        'inline constexpr char kTestRendererFail[] = "CALIPER_TEST_RENDERER_FAIL";\n'
    ),
    "registry/codes.toml": (
        '[prefixes.app]\n'
        'title = "Application Launch"\n\n'
        '[prefixes.blueprint]\n'
        'title = "Blueprint Format"\n\n'
        '[entries."app.instrument_process_service"]\n'
        'summary = "Unknown required service."\n\n'
        '[entries."app.launch_refused"]\n'
        'summary = "Launch refused."\n\n'
        '[entries."blueprint.unknown_source"]\n'
        'summary = "Unknown source."\n'
    ),
    "registry/commands.toml": '[[commands]]\nname = "app.stop_instrument"\n',
    "registry/versions.toml": (
        "[entries.abi_epoch]\n"
        "value = 4\n\n"
        "[entries.blueprint_format]\n"
        "value = 4\n"
    ),
    "src/runtime/instrument_host/negotiation.cpp": (
        'auto a = "Built for ABI epoch " + x + "; this host speaks " + y + " — check for an instrument update.";\n'
        'auto b = "Requires host compatibility version " + x + " or newer; this Caliper App has " + y + ".";\n'
        'auto c = "Requires a capability this host doesn\'t have: " + x + ".";\n'
        'auto d = "Built against libtorch " + x + "; this host provides " + (ok ? "no libtorch" : y) + ".";\n'
    ),
    "src/runtime/instrument_host/instrument_manifest.cpp": (
        'auto a = "manifest missing [instrument] table";\n'
        'auto b = "instrument.id is not a valid instrument id (lowercase reverse-DNS, "\n'
        '         "[a-z0-9.-]): ";\n'
        'auto c = "instrument.kind is not \\"library\\" or \\"blueprint\\": ";\n'
    ),
    "src/runtime/instrument_host/instrument_loader.h": (
        'inline constexpr const char* kDataStampName = ".caliper-data.toml";\n'
        'inline constexpr const char* kBlueprintPageUnavailable =\n'
        '    "An instrument written as a blueprint opens as a page, which this version of Caliper does not draw yet.";\n'
    ),
    "src/runtime/instrument_host/instrument_loader.cpp": (
        'auto code = caliper_codes::kAppInstrumentProcessService;\n'
        'auto sep = ": ";\n'
        'auto quote_check = \'"\';\n'
        'auto v = "Version " + a + " in " + b + " is used instead.";\n'
        'auto f1 = "could not lock the data schema in ";\n'
        'auto f2 = "missing export ";\n'
        'auto q1 = "crashed in create(): ";\n'
        'auto q2 = "crashed in ";\n'
        'auto pr1 = "Waiting for instrument cleanup.";\n'
        'auto pr2 = "A job of the previous instance still runs.";\n'
        'auto bp1 = "Requires the blueprint runtime, which this build of Caliper does not have.";\n'
        'auto bf1 = "blueprint file " + a + " could not be read";\n'
        'auto bf2 = "blueprint file " + a + " " + "has no line caliper_blueprint = <version> before its first table";\n'
        'auto bf3 = ":";\n'
    ),
    "src/runtime/instrument_host/instrument_blueprint.cpp": (
        'auto e = "blueprint file " + a + " could not be read";\n'
    ),
    "src/core/jobs/job_system.cpp": 'auto f = "background job \\"" + label + "\\": " + fault;\n',
    "src/core/platform/fault_text.h": (
        'inline constexpr const char* kSignalTexts[] = {\n'
        '    "SIGSEGV (invalid memory access)",\n'
        '    "SIGBUS (bad memory alignment/mapping)",\n'
        '    "SIGFPE (arithmetic fault)",\n'
        '    "SIGILL (illegal instruction)",\n'
        '    "signal",\n'
        '};\n'
    ),
    "src/core/platform/crash_guard_posix.cpp": (
        'auto a = "C++ exception: ";\n'
        'auto b = "C++ exception (non-std type)";\n'
    ),
    "src/core/platform/crash_guard_win.cpp": (
        'auto a = "C++ exception: ";\n'
        'auto b = "C++ exception (non-std type)";\n'
        'auto c = "SEH exception 0x%08lX";\n'
    ),
    "src/runtime/instrument_process/platform/surface_mac.mm": (
        'auto code = caliper_codes::kAppInstrumentProcessService;\n'
        'auto s = code + ": ";\n'
        'auto e = "Instrument process exited (" + x + ").";\n'
    ),
    "src/runtime/instrument_process/platform/surface_linux.cpp": (
        'auto code = caliper_codes::kAppInstrumentProcessService;\n'
        'auto s = code + ": ";\n'
        'auto e = "Instrument process exited (" + x + ").";\n'
    ),
    "src/app/api/process_start.cpp": (
        'auto s = "The previous instrument process is still closing.";\n'
    ),
    "src/app/application/instruments.cpp": (
        'auto s = "The previous instrument is still closing.";\n'
    ),
    "src/app/pages/landing_screen.cpp": 'auto s = "restart Caliper to reload";\n',
    "src/runtime/renderer/renderer_factory.cpp": (
        'auto d1 = "Metal";\n'
        'auto d2 = "Vulkan";\n'
        'auto r1 = "requested renderer not available on this platform";\n'
        'auto r2 = "=gl asks for the OpenGL renderer, which was removed; ";\n'
        'auto r3 = "this platform has no renderer: Caliper draws with Metal on macOS and "\n'
        '          "Vulkan on Windows";\n'
        'auto r4 = "the ";\n'
        'auto r5 = " renderer could not start (";\n'
    ),
    "src/runtime/renderer/platform/backend.h": (
        'const char* gl_recovery = "unset it, and Caliper draws with Metal on macOS and Vulkan on Windows";\n'
        'const char* start_suffix = "), and there is no fallback renderer until the WebGPU fallback through Dawn lands";\n'
    ),
    "src/runtime/renderer/platform/backend_linux.cpp": (
        'const char* gl_recovery = "unset it to use Vulkan on Linux";\n'
        'const char* start_suffix = ")";\n'
    ),
    "src/runtime/renderer/platform/backend_mac.cpp": "// mac backend\n",
    "src/runtime/renderer/platform/backend_win.cpp": "// win backend\n",
    "src/runtime/renderer/platform/backend_unsupported.cpp": "// unsupported backend\n",
    "src/runtime/renderer/host_renderer.h": 'auto s = "=1 made its start fail";\n',
    "src/runtime/renderer/platform/metal_renderer_mac.mm": (
        'auto raw = R"metal(const char* ignored = "not parsed";)metal";\n'
        'auto a = "no Metal device";\n'
        'auto b = "ImGui\'s Metal backend did not start";\n'
    ),
    "src/runtime/renderer/platform/vulkan_renderer_win.cpp": (
        'auto a = "no Vulkan loader";\n'
        'auto b = "no Vulkan device with a graphics queue";\n'
    ),
    "src/app/application/application.cpp": (
        'auto a = "caliper: ";\n'
        'auto b = "GLFW could not create a window";\n'
    ),
    "src/app/shot.cpp": 'auto a = "shot cannot draw offscreen: ";\n',
    "src/runtime/embed/embed_core.cpp": (
        'auto a = "caliper_core_create: ";\n'
        'auto b = "attach_canvas: ";\n'
    ),
}


class RefusalMessagesReferenceTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for rel, content in SYNTHETIC_FILES.items():
            self._write(rel, content)

    def _write(self, rel: str, content: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8", newline="\n")

    def _replace(self, rel: str, old: str, new: str) -> None:
        path = self.root / rel
        text = path.read_text(encoding="utf-8")
        self.assertIn(old, text)
        path.write_text(text.replace(old, new, 1), encoding="utf-8", newline="\n")

    def _run_main(self, argv: list[str]) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = checker.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_synthetic_repo_passes(self):
        rc, out, err = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 0, msg=out + err)
        self.assertEqual(err, "")
        self.assertIn("Refusal messages reference verified", out)

        rc_default, out_default, err_default = self._run_main(["--root", str(self.root)])
        self.assertEqual(rc_default, 0, msg=out_default + err_default)
        self.assertEqual(err_default, "")

    def test_cli_subprocess_exits_zero(self):
        script = HERE / "docs" / "check_refusal_messages_reference.py"
        proc = subprocess.run(
            [sys.executable, str(script), "--root", str(self.root), "--check"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
        self.assertIn("Refusal messages reference verified", proc.stdout)

    def test_negotiation_cpp_drift_fails(self):
        self._replace(
            "src/runtime/instrument_host/negotiation.cpp",
            "Built for ABI epoch ",
            "Compiled for ABI epoch ",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("Built for ABI epoch ", out)
        self.assertIn("Negotiation Refusals", out)

    def test_manifest_cpp_drift_fails(self):
        self._replace(
            "src/runtime/instrument_host/instrument_manifest.cpp",
            "manifest missing [instrument] table",
            "manifest lacks [instrument] table",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("manifest missing [instrument] table", out)
        self.assertIn("Failed Messages", out)

    def test_loader_cpp_drift_fails(self):
        self._replace(
            "src/runtime/instrument_host/instrument_loader.cpp",
            "could not lock the data schema in ",
            "cannot lock the data schema in ",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("could not lock the data schema in ", out)

    def test_renderer_factory_drift_fails(self):
        self._replace(
            "src/runtime/renderer/renderer_factory.cpp",
            "requested renderer not available on this platform",
            "requested renderer missing on this platform",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("requested renderer not available on this platform", out)
        self.assertIn("Renderer Selection", out)

    def test_backend_linux_drift_fails(self):
        self._replace(
            "src/runtime/renderer/platform/backend_linux.cpp",
            "unset it to use Vulkan on Linux",
            "unset it to use Vulkan",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("unset it to use Vulkan on Linux", out)

    def test_abi_epoch_drift_fails(self):
        self._replace(
            "sdk/instrument/include/caliper/abi.h",
            "#define CALIPER_ABI_EPOCH 4",
            "#define CALIPER_ABI_EPOCH 5",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("CALIPER_ABI_EPOCH", out)

    def test_host_version_drift_fails(self):
        self._replace(
            "src/runtime/instrument_host/host_version.h",
            'kHostVersionStr = "0.6.0"',
            'kHostVersionStr = "0.7.0"',
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("kHostVersionStr", out)

    def test_refusal_code_drift_fails(self):
        self._replace(
            "registry/codes.toml",
            '[entries."blueprint.unknown_source"]\nsummary = "Unknown source."\n',
            "",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("blueprint.unknown_source", out)

    def test_documented_template_typo_fails(self):
        self._replace(
            "docs/reference/refusal-messages.md",
            "`Waiting for instrument cleanup.`",
            "`Waiting for instrument cleanups.`",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("Waiting for instrument cleanups.", out)

    def test_linux_vulkan_example_drift_fails(self):
        self._replace(
            "src/runtime/renderer/host_renderer.h",
            "=1 made its start fail",
            "=1 forced failure",
        )
        rc, out, _ = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("Linux Vulkan example", out)

    def test_invalid_root_exits_two(self):
        with tempfile.TemporaryDirectory() as empty_dir:
            rc, _, err = self._run_main(["--root", empty_dir, "--check"])
            self.assertEqual(rc, 2)
            self.assertIn("not the repository root", err)

    def test_missing_source_file_exits_two(self):
        (self.root / "src/runtime/instrument_host/negotiation.cpp").unlink()
        rc, _, err = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(rc, 2)
        self.assertIn("missing required file", err)

    def test_real_repository_passes(self):
        rc, out, err = self._run_main(["--root", str(ROOT), "--check"])
        self.assertEqual(rc, 0, msg=out + err)
        self.assertEqual(err, "")


if __name__ == "__main__":
    unittest.main()
