"""Unit tests for tools/docs/check_wire_messages_reference.py."""

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
ROOT = HERE.parent
if str(HERE / "docs") not in sys.path:
    sys.path.insert(0, str(HERE / "docs"))

import check_wire_messages_reference as chk


class CheckWireMessagesReferenceTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for rel in chk.REQUIRED_FILES:
            src = ROOT / rel
            dst = self.root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(src.read_bytes())

    def _read(self, rel: str) -> str:
        return (self.root / rel).read_text(encoding="utf-8")

    def _write(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def _replace_once(self, rel: str, old: str, new: str) -> str:
        original = self._read(rel)
        self.assertIn(old, original, f"expected snippet in {rel}")
        self._write(rel, original.replace(old, new, 1))
        return original

    def _run_cli(self, *argv: str) -> tuple[int, str, str]:
        out = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = chk.main(list(argv))
        return code, out.getvalue(), err.getvalue()

    def test_copied_repo_passes_default_check_and_subprocess(self) -> None:
        code, out, err = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 0, out + err)
        self.assertIn("verified", out)
        self.assertEqual(err, "")

        code_flag, out_flag, err_flag = self._run_cli("--root", str(self.root), "--check")
        self.assertEqual(code_flag, 0, out_flag + err_flag)
        self.assertIn("verified", out_flag)

        proc = subprocess.run(
            [
                sys.executable,
                str(HERE / "docs" / "check_wire_messages_reference.py"),
                "--root",
                str(self.root),
                "--check",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("verified", proc.stdout)

    def test_real_repo_root_passes(self) -> None:
        code, out, err = self._run_cli("--root", str(ROOT))
        self.assertEqual(code, 0, out + err)
        self.assertIn("verified", out)

    def test_live_net_header_macro_enum_and_limit_drift_fail(self) -> None:
        orig = self._replace_once(
            chk.LIVE_NET_H_REL,
            "#define CALIPER_NET_LIMIT_RATE_HZ       240u",
            "#define CALIPER_NET_LIMIT_RATE_HZ       120u",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("CALIPER_NET_LIMIT_RATE_HZ", out)
        self._write(chk.LIVE_NET_H_REL, orig)

        self._replace_once(
            chk.LIVE_NET_H_REL,
            "CALIPER_NET_KIND_HISTOGRAM = 5",
            "CALIPER_NET_KIND_HISTOGRAM = 15",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("histogram", out)
        self._write(chk.LIVE_NET_H_REL, orig)

        self._replace_once(
            chk.LIVE_NET_H_REL,
            '#define CALIPER_NET_CAP_SESSION_ENDS "session_ends"',
            '#define CALIPER_NET_CAP_SESSION_ENDS "close_reasons"',
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("close_reasons", out)
        self._write(chk.LIVE_NET_H_REL, orig)

        self._replace_once(
            chk.LIVE_NET_H_REL,
            "#define CALIPER_NET_MAX_PARAMS          64u",
            "#define CALIPER_NET_MAX_PARAMS          128u",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("CALIPER_NET_MAX_PARAMS", out)

    def test_wire_messages_python_field_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.WIRE_MESSAGES_PY_REL,
            'return _drop_none({"role": self.role,',
            'return _drop_none({"extra_key": None, "role": self.role,',
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("extra_key", out)
        self._write(chk.WIRE_MESSAGES_PY_REL, orig)

        self._replace_once(
            chk.WIRE_MESSAGES_PY_REL,
            'return cls(_req(f.meta, "nonce", _u32, "a uint32"))',
            'return cls(_req(f.meta, "nonce", _uint, "a uint32"))',
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("missing _u32 check", out)

    def test_wire_controls_python_field_and_op_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.WIRE_CONTROLS_PY_REL,
            'OP_INTERPRET = "interpret"',
            'OP_INTERPRET = "inspect"',
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("OPS drift", out)
        self._write(chk.WIRE_CONTROLS_PY_REL, orig)

        self._replace_once(
            chk.WIRE_CONTROLS_PY_REL,
            '"error": self.error, "result": self.result})',
            '"error": self.error})',
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("control_reply", out)
        self.assertIn("result", out)

    def test_shared_colors_colormap_count_drift_fails(self) -> None:
        data = json.loads(self._read(chk.SHARED_COLORS_REL))
        for entry in data["colormaps"]["entries"]:
            if entry.get("id") == 15:
                entry["live_wire_v3"] = False
                break
        self._write(chk.SHARED_COLORS_REL, json.dumps(data, indent=2) + "\n")
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("colormap", out)

    def test_connection_messages_table_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.CONNECTION_DOC_REL,
            "| `role` | string | `viewer` or `producer` |\n",
            "",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("hello table missing key(s): role", out)
        self._write(chk.CONNECTION_DOC_REL, orig)

        self._replace_once(
            chk.CONNECTION_DOC_REL,
            "| `in_reply_to` | integer (uint32), optional |",
            "| `in_reply_to` | integer, optional |",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("must include `uint32`", out)

    def test_data_messages_table_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.DATA_DOC_REL,
            "| `axes` | array of objects, optional |",
            "| `axes` | array of objects |",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("snapshot.axes must be marked optional", out)
        self._write(chk.DATA_DOC_REL, orig)

        self._replace_once(
            chk.DATA_DOC_REL,
            "Integer ID from 0 to 15 in",
            "Integer ID from 0 to 14 in",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("0 to 15", out)

    def test_data_view_messages_table_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.DATA_VIEW_DOC_REL,
            "| `max_points` | Points | 100,000 | 1,000,000 | The most points in the payload |\n",
            "",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("Budget table missing key(s): max_points", out)
        self._write(chk.DATA_VIEW_DOC_REL, orig)

        self._replace_once(
            chk.DATA_VIEW_DOC_REL,
            "66,060,176",
            "66,000,000",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("66,060,176", out)

    def test_linked_selection_messages_table_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.SELECTION_DOC_REL,
            "| `details_error` | string, optional | Why `details` is missing although the script provides details for the space, at most 1,024 bytes |\n",
            "",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("selection table missing key(s): details_error", out)
        self._write(chk.SELECTION_DOC_REL, orig)

        self._replace_once(
            chk.SELECTION_DOC_REL,
            "at most 16 item spaces",
            "at most 64 item spaces",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("16 item spaces", out)

    def test_run_control_messages_table_drift_fails(self) -> None:
        orig = self._replace_once(
            chk.CONTROL_DOC_REL,
            "| `result` | object, optional | Required for `interpret` with status `ok`, forbidden otherwise: bounded JSON object of at most 262,144 bytes (`CALIPER_NET_INTERPRET_MAX_BYTES`) |\n",
            "",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("control_reply table missing key(s): result", out)
        self._write(chk.CONTROL_DOC_REL, orig)

        self._replace_once(
            chk.CONTROL_DOC_REL,
            ", or `text` (capability `text_params`, valid UTF-8 without NUL, at most 4,096 bytes)",
            "",
        )
        code, out, _ = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 1)
        self.assertIn("param.type missing `text`", out)

    def test_invalid_root_and_missing_source_exit_two(self) -> None:
        code, _, err = self._run_cli("--root", str(self.root / "missing-root"))
        self.assertEqual(code, 2)
        self.assertTrue(err.startswith("error:"), err)

        (self.root / chk.LIVE_NET_H_REL).unlink()
        code, _, err = self._run_cli("--root", str(self.root))
        self.assertEqual(code, 2)
        self.assertIn("missing required file", err)


if __name__ == "__main__":
    unittest.main()
