"""Shared fixtures for the registry tests."""

import contextlib
import io
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[2] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))

import registry  # noqa: E402


class RegistryCommandMixin:
    def _write(self, root: Path, rel: str, text: str) -> Path:
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def _run_main(self, argv: list[str]) -> tuple[int, str, str]:
        stdout = io.StringIO()
        stderr = io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = registry.main(argv)
        return code, stdout.getvalue(), stderr.getvalue()
