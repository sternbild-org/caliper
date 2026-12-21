"""Check device selection in the Python and C++ bindings."""
from __future__ import annotations

import argparse
import ast
from pathlib import Path
import re
import tomllib


ROOT = Path(__file__).resolve().parents[1]
# These are the source of the mapping, the generated tables and the upstream
# protocol declarations. Tests need concrete devices as independent inputs.
EXTERNAL = {
    "sdk/python/caliper/_device.py",
    "sdk/python/caliper/_devices_gen.py",
    "sdk/python/caliper/_env_gen.py",
    "sdk/python/src/dlpack.h",
}
# The registry check verifies these exact blocks in the installed headers and
# in the standalone startup hook. A generated marker elsewhere has no effect.
BLOCKS = {
    "sdk/cpp/include/caliper/caliper.hpp": ("device types", "device descriptors", "device accessors", "buffer factories"),
    "sdk/cpp/include/caliper/embed.hpp": ("device cases",),
    "sdk/python/caliper/_load_stages.py": ("warmup device",),
}


def names(root):
    rows = tomllib.loads((root / "registry/devices.toml").read_text())["devices"]
    # Vendor names and framework aliases can precede a new registry entry.
    words = {"apple", "amd", "intel", "nvidia", "rocm", "hip", "xpu"}
    for kind, row in rows.items():
        words.update((kind.lower(), row["torch"], row["cpp"].lower()))
    # The C++ API also uses cpu in local names and in the public host copy
    # callback. Check the host kind in expressions and strings separately.
    words.remove(rows["CPU"]["torch"])
    return "|".join(map(re.escape, sorted(words)))


def python_tokens(text):
    tree = ast.parse(text)
    docs = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)):
            if ast.get_docstring(node, clean=False) is not None:
                docs.add(node.body[0].value)
        if isinstance(node, ast.Constant) and isinstance(node.value, str) and node not in docs:
            yield node.lineno, node.value
        elif isinstance(node, ast.Attribute):
            yield node.lineno, node.attr
        elif isinstance(node, ast.Name):
            yield node.lineno, node.id
        elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            yield node.lineno, node.name
        elif isinstance(node, ast.alias):
            yield node.lineno, node.name
        elif isinstance(node, ast.ImportFrom) and node.module:
            yield node.lineno, node.module


def violations(path, text, words):
    for block in BLOCKS.get(path, ()):
        text = re.sub(rf"(?m)^ *(?://|#) BEGIN generated {block}\n([\s\S]*?)^ *(?://|#) END generated {block}$",
                      lambda m: "\n" * m[0].count("\n"), text)
    # Match words in identifiers as well as qualified names and strings.
    device = rf"(?<![a-z0-9])(?:{words})(?![a-z0-9])"
    if path.endswith((".py", ".pyi")):
        pattern = re.compile(rf"(?i){device}|\b(?:is_)?cpu\b|__dlpack_device__|_devices_gen|\bDeviceKind\b")
        tokens = python_tokens(text)
    else:
        # Ignore comments but retain quoted strings and their source lines.
        text = re.sub(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*[\s\S]*?\*/',
                      lambda m: m[0] if m[0].startswith('"') else "\n" * m[0].count("\n"), text)
        pattern = re.compile(
            rf'(?i){device}|\bk(?:DL)?(?:{words}|cpu)\b|(?:[."]|::)\s*cpu\b|\b(?:is_|CALIPER_DEV_)cpu\b')
        tokens = enumerate(text.splitlines(), 1)
    for line, token in tokens:
        if match := pattern.search(token):
            yield f"{path}:{line}: {match[0]} belongs in the device adapter"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    root = parser.parse_args().root
    words = names(root)
    errors = []
    for folder in ("sdk/python", "sdk/cpp"):
        for file in sorted((root / folder).rglob("*")):
            path = file.relative_to(root).as_posix()
            if path in EXTERNAL or "tests" in file.relative_to(root).parts:
                continue
            if file.suffix in {".py", ".pyi", ".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".m", ".mm", ".cu", ".cuh"}:
                errors.extend(violations(path, file.read_text(encoding="utf-8"), words))
    for error in errors:
        print(error)
    return bool(errors)


if __name__ == "__main__":
    raise SystemExit(main())
