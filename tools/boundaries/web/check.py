"""Collect package boundary diagnostics from ESLint's JSON report."""

import json
from pathlib import Path
import subprocess

from tools.boundaries.git_base import tree_files

HERE = Path(__file__).resolve().parent


def scan(root):
    # Check source and test files, including the build scripts, without local build output.
    sources = [
        name for name in tree_files(root)
        if name.startswith(("sdk/js/", "web/"))
        and Path(name).suffix in {".ts", ".tsx", ".mts", ".cts", ".js", ".jsx", ".mjs", ".cjs"}
        and (root / name).is_file()
    ]
    if not sources:
        raise ValueError("No JavaScript or TypeScript sources")
    # Inline directives must not disable the package boundary.
    result = subprocess.run([
        HERE / "node_modules/.bin/eslint", "--config", HERE / "eslint.config.mjs",
        "--no-inline-config", "--format", "json", *sources,
    ], cwd=root, stdout=subprocess.PIPE, text=True)
    # ESLint exits 1 for lint errors and 2 for invocation or config errors.
    if result.returncode not in (0, 1):
        result.check_returncode()
    files = json.loads(result.stdout)
    if not files:
        raise ValueError("ESLint found no JavaScript or TypeScript sources")
    for file in files:
        path = Path(file["filePath"]).relative_to(root.resolve())
        reported = set()
        for diagnostic in file["messages"]:
            if diagnostic["ruleId"] not in {"import/no-restricted-paths", "caliper/entry-points", "no-restricted-syntax"}:
                raise ValueError(f"{path}: {diagnostic['message']}")
            # Both rules can flag the same import from Caliper JS into Caliper Web.
            location = diagnostic["line"], diagnostic["column"]
            if location not in reported:
                reported.add(location)
                yield path.as_posix(), diagnostic["message"]
