"""Collect only the restricted-path diagnostics from ESLint's JSON report."""

import json
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent


def scan(root):
    # Inline directives must not disable the package boundary.
    result = subprocess.run([
        HERE / "node_modules/.bin/eslint", "--config", HERE / "eslint.config.mjs",
        "--no-inline-config", "--format", "json", "sdk/js", "web/src",
    ], cwd=root, stdout=subprocess.PIPE, text=True)
    # ESLint exits 1 for lint errors and 2 for invocation or config errors.
    if result.returncode not in (0, 1):
        result.check_returncode()
    files = json.loads(result.stdout)
    if not files:
        raise ValueError("ESLint found no TypeScript sources")
    for file in files:
        path = Path(file["filePath"]).relative_to(root.resolve())
        for diagnostic in file["messages"]:
            if diagnostic["ruleId"] != "import/no-restricted-paths":
                raise ValueError(f"{path}: {diagnostic['message']}")
            yield path.as_posix(), diagnostic["message"]
