"""Report literal durations in the product sources tracked by Git.

The type system cannot check a wait that bypasses a constant. Skip the exact
generated definitions and the checked literals of immutable saved pieces.
"""

from __future__ import annotations

import ast
import re
import subprocess
import sys
import tomllib
from collections import defaultdict
from pathlib import Path

if __package__:
    from . import registry_limits
else:
    import registry_limits

ROOT = Path(__file__).resolve().parents[1]
SOURCE = {
    ".c",
    ".cc",
    ".cu",
    ".cuh",
    ".cxx",
    ".cpp",
    ".h",
    ".hpp",
    ".inc",
    ".inl",
    ".ipp",
    ".m",
    ".mm",
    ".py",
    ".ts",
    ".tsx",
    ".luau",
}
NUMBER = r"(?:\d[\d'_]*(?:\.\d*)?|\.\d+)(?:[eE][-+]?\d+)?"
UNIT = r"(?:nano|micro|milli)?seconds|minutes|hours|days|weeks|months|years"
# An arbitrary _s suffix can mean size. Intervals also count updates and
# protocol error codes can end in TIMEOUT. Look for a unit or a time operation.
SECOND_FIELD = (
    r"(?i:(?:\w+_)?(?:timeout|delay|duration|interval|period|age|deadline|wait|"
    r"linger|grace|poll|elapsed|silence|backoff|idle|retry|hold|time|budget)_s)"
)
FIELD = (
    rf"(?:{SECOND_FIELD}|\w*_(?:ms|us|ns|sec|seconds|delay|duration)(?:_cap|_min|_max|_default)?|"
    r"[A-Z_0-9]+_(?:MS|US|NS|SECONDS|DELAY|DURATION)|"
    r"\w+(?:Ms|Ns|Us|Seconds|Milliseconds|Microseconds|Nanoseconds|Delay|Duration)|"
    r"timeout|delay|duration|seconds|interval|deadline)"
)
# A zero probes readiness or yields execution. Unit conversions use a named rate.
LITERAL = re.compile(
    rf"\b(?:{UNIT}|duration(?:<[^;(){{}}]*>)?)\s*(?:\w+\s*)?[({{]\s*(?P<chrono>{NUMBER})"
    rf"|\b(?:Date\.now|performance\.now|os\.clock|now_ms|now_ns|monotonic_ms)\(\)\s*[+-]\s*(?P<clock>{NUMBER})"
    rf"|(?<![\w.])(?P<suffix>{NUMBER})(?:ns|us|ms|s|min|h)\b"
    rf"|\b(?:elapsed|now\s*-\s*(?:\w+\.)?\w+)\s*[<>]=?\s*(?P<elapsed>{NUMBER})"
    rf"|\b(?:[us]?sleep|Sleep|sleep_for|wait|wait_for|terminate|poll|glfwWaitEventsTimeout)\s*\(\s*(?P<wait>{NUMBER})"
    rf"|\b(?P<name>{FIELD})\b\s*(?::\s*(?:int|float|number))?\s*(?:[{{=:]|[<>]=?)\s*(?P<field>{NUMBER})"
    rf"|\b(?:setTimeout|setInterval)\s*\((?:[^()]|\([^()]*\))*?,\s*(?P<timer>{NUMBER})\s*\)"
    rf"|^\s*#define\s+(?P<macro_name>{FIELD})\s+\(?(?P<macro>{NUMBER})",
    re.MULTILINE,
)
CPP_COMMENTS = re.compile(
    r"""//[^\n]*|/\*[\s\S]*?\*/|R"([^()\s]*)\([\s\S]*?\)\1"|"(?:\\.|[^"\\])*"|(?<!\w)'(?:\\.|[^'\\])*'|`(?:\\.|[^`\\])*`"""
)
LUA_COMMENTS = re.compile(
    r"""--\[(=*)\[[\s\S]*?\]\1\]|--[^\n]*|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*' """,
    re.VERBOSE,
)
PYTHON_TIME = re.compile(
    rf"{SECOND_FIELD}|[a-z_]+_timeout|"
    r"(?i:.*_(?:ms|us|ns|sec|seconds|delay|duration)(?:_cap|_min|_max|_default)?|"
    r"max_age|timeout|delay|duration|seconds|interval|deadline|wait)"
)


def python_literals(text):
    for node in ast.walk(ast.parse(text)):
        pairs = []
        if isinstance(node, ast.Call):
            func = getattr(node.func, "attr", getattr(node.func, "id", None))
            if func in {
                "sleep",
                "wait",
                "join",
                "poll",
                "settimeout",
                "result",
                "Timeout",
                "timedelta",
                "call_later",
            }:
                pairs.extend(("timeout", arg) for arg in node.args[:1])
            if func in {"wait_for", "wait_for_connect"}:
                pairs.extend(("timeout", arg) for arg in node.args[1:2])
            for kw in node.keywords:
                if kw.arg:
                    is_duration = func == "timedelta" or (
                        func == "Timeout" and kw.arg in {"connect", "read", "write", "pool"}
                    )
                    pairs.append(("duration" if is_duration else kw.arg, kw.value))
        if (
            isinstance(node, ast.BinOp)
            and isinstance(node.op, (ast.Add, ast.Sub))
            and isinstance(node.left, ast.Call)
            and ast.unparse(node.left.func).split(".")[-1]
            in {"monotonic", "perf_counter", "time"}
        ):
            pairs.append(("duration", node.right))
        if isinstance(node, (ast.Assign, ast.AnnAssign)):
            targets = node.targets if isinstance(node, ast.Assign) else [node.target]
            for target in targets:
                if isinstance(target, (ast.Tuple, ast.List)) and isinstance(
                    node.value, (ast.Tuple, ast.List)
                ):
                    pairs.extend(
                        (ast.unparse(t), v)
                        for t, v in zip(target.elts, node.value.elts)
                    )
                else:
                    pairs.append((ast.unparse(target).rsplit(".", 1)[-1], node.value))
        if isinstance(node, ast.arguments):
            pos = node.posonlyargs + node.args
            pairs.extend(
                (arg.arg, value)
                for arg, value in zip(reversed(pos), reversed(node.defaults))
            )
            pairs.extend(
                (arg.arg, value)
                for arg, value in zip(node.kwonlyargs, node.kw_defaults)
            )
        for name, value in pairs:
            if not PYTHON_TIME.fullmatch(name):
                continue
            values = (
                [value.body, value.orelse] if isinstance(value, ast.IfExp) else [value]
            )
            for v in values:
                if (
                    isinstance(v, ast.Constant)
                    and type(v.value) in (int, float)
                    and v.value > 0
                ):
                    yield v.lineno


def literals(file, text):
    if file.endswith(".py"):
        yield from python_literals(text)
        return
    pattern = LUA_COMMENTS if file.endswith(".luau") else CPP_COMMENTS
    code = pattern.sub(lambda m: " " + "\n" * m[0].count("\n"), text)
    for match in LITERAL.finditer(code):
        value = float(match[match.lastgroup].replace("'", "").replace("_", ""))
        name = match["name"] or match["macro_name"] or ""
        if name.endswith(("_per_sec", "PerMs")):
            continue
        if (name or match["elapsed"]) and re.match(
            r"[uUlLfF]*\s*/\s*[a-zA-Z_]", code[match.end() :]
        ):
            continue
        if value > 0:
            yield code.count("\n", 0, match.start(match.lastgroup)) + 1


def product_files(root):
    paths = subprocess.check_output(
        [
            "git",
            "ls-files",
            "-z",
            "--",
            "src",
            "sdk",
            "examples",
            "web/src",
            "web/wasm",
            "web/docs-embed",
        ],
        cwd=root,
    )
    for file in paths.decode().split("\0"):
        p = Path(file)
        if p.suffix not in SOURCE or file in registry_limits.TABLES:
            continue
        if {"test", "tests", "testing", "_web"} & set(p.parts):
            continue
        # The native test and screenshot drivers use *_main.cpp. Product
        # executables use main.cpp and remain in the scan.
        if p.parts[0] == "src" and p.name.endswith("_main.cpp"):
            continue
        yield file


def registered(data):
    sections = defaultdict(list)
    for file, begin, end, body in registry_limits.blocks(data):
        sections[file].append(f"{begin}\n{body}{end}")
    copies = defaultdict(list)
    for row in data["limit"].values():
        if row["status"] != "active":
            continue
        for copy in row.get("copies", []):
            if not copy["file"].endswith(".luau") or "(?P<value>" not in copy["pattern"]:
                continue
            copies[copy["file"]].append(
                (re.compile(copy["pattern"], re.MULTILINE), row.get("value"))
            )
    return sections, copies


def unregistered(text, sections, copies):
    for block in sections:
        text = text.replace(block, "\n" * block.count("\n"), 1)
    for pattern, expected in copies:

        def clear(match, expected=expected):
            if (
                not isinstance(expected, (float, int))
                or float(match["value"].replace("_", "")) != expected
            ):
                return match[0]
            start, end = match.span("value")
            return (
                match[0][: start - match.start()]
                + "0"
                + match[0][end - match.start() :]
            )

        text = pattern.sub(clear, text, count=1)
    return text


def main():
    data = tomllib.loads((ROOT / "registry/limits.toml").read_text(encoding="utf-8"))
    sections, copies = registered(data)
    issues = []
    for file in product_files(ROOT):
        text = (ROOT / file).read_text(encoding="utf-8")
        lines = text.splitlines()
        source = unregistered(text, sections[file], copies[file])
        for n in sorted(set(literals(file, source))):
            issues.append(f"{file}:{n}: {lines[n - 1].strip()}")
    if issues:
        print(
            "Remove each literal duration or register its source in registry/limits.toml.",
            file=sys.stderr,
        )
        print("\n".join(issues), file=sys.stderr)
    return int(bool(issues))


if __name__ == "__main__":
    sys.exit(main())
