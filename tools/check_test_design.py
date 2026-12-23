"""Compare test design violations in Git and the working tree without running test code."""

import argparse
import ast
from collections import Counter, defaultdict
import json
from pathlib import Path, PurePosixPath
import re
import subprocess
from tempfile import TemporaryDirectory

from tools import git_base
from tools.boundaries.check import NATIVE
from tools.check_app_names_no_instrument import STRING_LITERAL, strip_comments

WEB = {".js", ".ts", ".mjs", ".cjs", ".tsx"}
SETUP = {
    "CMakeLists.txt",
    "CMakePresets.json",
    "conftest.py",
    "package.json",
    "pyproject.toml",
    "pytest.ini",
    "tox.ini",
    "setup.cfg",
}
DRIVERS = {"CALIPER_TEST_UI", "CALIPER_TEST_BLUEPRINT_UI"}
# The generated C++ constants select the same two environment variables.
CPP_DRIVERS = {"kTestUi": "CALIPER_TEST_UI", "kTestBlueprintUi": "CALIPER_TEST_BLUEPRINT_UI"}


def pointer_steps(text):
    """Count the action and target, independent of the number of driver launches."""
    driver, _, script = text.partition("=")
    if driver not in DRIVERS:
        script = text
    for step in script.split(";"):
        words = step.split()
        if len(words) < 2:
            continue
        verb, name, *args = words
        if '"' in name or "'" in name:
            continue
        if verb in {"click", "menu", "release"}:
            # The optional pair is a position. Do not count driver error messages.
            if args:
                if len(args) != 2 or name.startswith(("panel:", "ui:")):
                    continue  # A point inside a panel or plot.
                try:
                    for coordinate in args:
                        float(coordinate)
                except ValueError:
                    continue
        elif verb == "drag":
            # A whole interpolated point can be a pen sample with no control name.
            if "to" not in args or name == "{}" or name.startswith(("panel:", "graph:pin:", "graph:node:")):
                continue
        elif verb in {"focus", "toggle"}:
            if args:
                continue
        elif verb == "set":
            # The live driver clicks a parameter before it types the value.
            if len(args) != 1:
                continue
        else:
            continue
        if name not in {"canvas", "graph:canvas"}:
            yield "driver", f"{verb} {name}"


def reads(name):
    path = PurePosixPath(name)
    if path.name in SETUP or path.name.startswith("playwright.config.") or name == "tools/sanitize.sh":
        return True
    if path.parts[0] == ".github":
        return path.suffix in {".yml", ".yaml", ".sh", ".ps1", ".py"}
    if path.suffix == ".cmake":
        return True
    return ("tests" in path.parts or "test" in path.parts) and path.suffix in (
        NATIVE | WEB | {".py", ".sh", ".ps1", ".rs", ".ini", ".toml", ".yml", ".yaml"}
    )


def python_sleeps(files):
    # Ruff resolves imports and their aliases independently for each module.
    banned = ", ".join(f'"{api}" = {{msg = "Wait for the event"}}' for api in ("time.sleep", "asyncio.sleep"))
    with TemporaryDirectory() as folder:
        # Use neutral filenames. Neither a checkout nor its lint configuration
        # may change the rules for the two snapshots.
        names = {}
        for i, (name, source) in enumerate(files.items()):
            filename = f"case_{i}.py"
            (Path(folder) / filename).write_text(source, encoding="utf-8")
            names[filename] = name
        if not names:
            return
        result = subprocess.run(
            [
                "ruff",
                "check",
                "--isolated",
                "--no-cache",
                "--ignore-noqa",
                "--output-format=json",
                "--select=TID251",
                "--config",
                f"lint.flake8-tidy-imports.banned-api = {{{banned}}}",
                folder,
            ],
            stdout=subprocess.PIPE,
            text=True,
        )
        # Ruff exits 1 on diagnostics and 2 on a tool error.
        if result.returncode not in (0, 1):
            result.check_returncode()
        for hit in json.loads(result.stdout):
            name = names[Path(hit["filename"]).name]
            if hit["code"] != "TID251":
                raise ValueError(f"{name}: {hit['message']}")
            yield name, hit["message"]


def number(node):
    return isinstance(node, ast.Constant) and type(node.value) in (int, float)


def successful_exit(node):
    if isinstance(node, ast.Return):
        return node.value is None or (isinstance(node.value, ast.Constant) and node.value.value in (None, 0))
    if isinstance(node, (ast.Expr, ast.Raise)):
        call = node.value if isinstance(node, ast.Expr) else node.exc
        if isinstance(call, ast.Call) and ast.unparse(call.func) in {"sys.exit", "exit", "SystemExit"}:
            return not call.args or (number(call.args[0]) and call.args[0].value == 0)
    return False


def python_skips(node):
    body = getattr(node, "body", None)
    if not isinstance(body, list):
        return
    for index, statement in enumerate(body):
        if not successful_exit(statement):
            continue
        if isinstance(node, ast.ExceptHandler) and node.type and "skip" in ast.unparse(node.type).lower():
            yield "skip", f"successful exit after {ast.unparse(node.type)}"
        elif index and isinstance(body[index - 1], ast.Expr):
            call = body[index - 1].value
            if isinstance(call, ast.Call) and ast.unparse(call.func) == "print":
                if any(re.search(r"\bskip(?:ped)?\b", ast.unparse(arg), re.I) for arg in call.args):
                    yield "skip", "successful exit after a skip message"


def python_cases(name, source):
    fragments = set()
    for node in ast.walk(ast.parse(source, filename=name)):
        yield from python_skips(node)
        # Keep the step boundaries across substitutions in a format string.
        if isinstance(node, ast.JoinedStr):
            fragments.update(node.values)
            yield from pointer_steps("".join(
                part.value if isinstance(part, ast.Constant) else "{}" for part in node.values
            ))
        if isinstance(node, ast.Name):
            value = node.id
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            value = node.value.partition("=")[0]
            if node not in fragments:
                yield from pointer_steps(node.value)
        elif isinstance(node, ast.Attribute):
            value = node.attr
        elif isinstance(node, ast.keyword):
            value = node.arg
        else:
            value = None
        if value in DRIVERS:
            yield "driver", value
        if isinstance(node, ast.keyword) and node.arg and number(node.value):
            if node.arg.endswith(("timeout", "timeout_s", "timeout_ms", "limit_s")):
                yield "time", f"{node.arg}={node.value.value}"
            if node.arg == "reruns" and node.value.value > 0:
                yield "retry", f"reruns={node.value.value}"
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add) and number(node.right):
            if isinstance(node.left, ast.Call) and ast.unparse(node.left.func).split(".")[-1] in (
                "monotonic",
                "perf_counter",
                "time",
            ):
                yield "time", f"deadline + {node.right.value}"
        if not isinstance(node, ast.Call):
            continue
        func = node.func
        method = func.attr if isinstance(func, ast.Attribute) else getattr(func, "id", "")
        if method == "wait_for_timeout":
            yield "time", method
        if method in {"wait", "join", "result", "acquire", "settimeout", "communicate", "wait_for", "alarm"}:
            index = 1 if method in {"acquire", "wait_for", "communicate"} else 0
            if len(node.args) > index and number(node.args[index]):
                yield "time", f"{method}({node.args[index].value})"
        if method == "add_argument" and node.args and isinstance(node.args[0], ast.Constant):
            if not str(node.args[0].value).endswith(("-limit-s", "-timeout", "-timeout-s")):
                continue
            for arg in node.keywords:
                if arg.arg == "default" and number(arg.value):
                    yield "time", f"{node.args[0].value}={arg.value.value}"


# GPU Tests in Testing documents this failure mode. The doctest runner
# treats a bare return after a message as a successful test.
BARE_SKIP = re.compile(
    r'\b(?:(?:MESSAGE|printf|fprintf)\s*\(|(?:cout|cerr)\s*<<)[^;]*?"([^"\n]*(?:skipped|skip:|no GPU|no Metal device)[^"\n]*)"'
    r"[^;]*;\s*return\s*(?:0|EXIT_SUCCESS)?\s*;",
    re.I,
)


# Match durations in waits, not timestamps in the data of a test.
SLEEP = re.compile(r"\b(sleep_for|sleep_until|sleep|usleep|nanosleep|Sleep)\s*\(")
DURATION = r"(?:(?:std::)?chrono::)?(?:(?:nano|micro|milli)?seconds|minutes|hours)\s*[{(]\s*[\d.']+\s*[})]|[\d.']+(?:ns|us|ms|s|min|h)\b"
# A condition variable takes a lock before the duration. A future does not.
WAIT = re.compile(r"\b(wait\w*|try_\w+_for)\s*\(\s*(?:[^,();]+,\s*)?(" + DURATION + r")")
DEADLINE = re.compile(r"\bnow\s*\(\s*\)\s*\+\s*(" + DURATION + r")")


# A C++ script can span adjacent literals or use a raw string delimiter.
CPP_STRING = re.compile(r'R"(\w*)\((.*?)\)\1"|' + STRING_LITERAL.pattern, re.DOTALL)


def native_strings(source):
    end, parts = 0, []
    for match in CPP_STRING.finditer(source):
        if parts and source[end:match.start()].strip():
            yield "".join(parts)
            parts.clear()
        parts.append(match[2] if match[1] is not None else match[3])
        end = match.end()
    if parts:
        yield "".join(parts)


def native_cases(source):
    source = strip_comments(source)
    for literal in native_strings(source):
        driver = literal.partition("=")[0]
        if driver in DRIVERS:
            yield "driver", driver
        yield from pointer_steps(literal)
    for message in BARE_SKIP.findall(source):
        yield "skip", message.strip()
    code = STRING_LITERAL.sub("", source)
    for identifier, driver in CPP_DRIVERS.items():
        for _ in re.finditer(rf"\b{identifier}\b", code):
            yield "driver", driver
    for _ in re.finditer(r"(?:\.|->)sleep_ms\s*\(", code):
        yield "time", "sleep_ms"
    for timeout in re.findall(r"\bscaled_wait\s*\(\s*([0-9]+)\s*\)", code):
        yield "time", f"scaled_wait({timeout})"
    for timeout in re.findall(r"\bpoll\s*\([^,;]+,[^,;]+,\s*([1-9]\d*)\s*\)", code):
        yield "time", f"poll({timeout})"
    for call in SLEEP.findall(code):
        yield "time", call
    for call, duration in WAIT.findall(code):
        yield "time", call + " " + "".join(duration.split())
    for duration in DEADLINE.findall(code):
        yield "time", "deadline " + "".join(duration.split())


def browser_cases(files):
    if files:
        script = Path(__file__).parent / "boundaries/web/test-design.mjs"
        result = subprocess.run(
            ["node", script],
            input=json.dumps([sorted(DRIVERS), files]),
            check=True,
            stdout=subprocess.PIPE,
            text=True,
        )
        yield from json.loads(result.stdout)


# CTest until-fail stops on a failure. An npm fetch retry does not rerun a test.
RETRY = re.compile(
    r"(--repeat(?:=|\s+)(?:until-pass|after-timeout):|--(?:reruns|retries|retry-times|retry-failed)(?:=|\s+))"
    r"([1-9]\d*|\$\S+)"
)
# A CTest timeout of zero disables the timeout.
LIMIT = re.compile(r"\bTIMEOUT\s+([1-9]\d*)\b|(--limit-s|--timeout)(?:\s+|=)([1-9]\d*(?:\.\d+)?)")
# Test launchers can assign the whole script in shell, workflow or web setup.
DRIVER_ASSIGNMENT = re.compile(
    rf"""\b(?:{"|".join(sorted(DRIVERS))})\b["']?\s*[:=]\s*(['"`])([^\n]*?)\1"""
)


def setup_cases(text):
    for line in text.splitlines():
        if line.lstrip().startswith(("#", "//")):
            continue
        for driver in DRIVERS:
            for _ in re.finditer(rf"\b{driver}\b", line):
                yield "driver", driver
        for _, script in DRIVER_ASSIGNMENT.findall(line):
            yield from pointer_steps(script)
        for count in re.findall(r"\breruns\s*=\s*([1-9]\d*)", line):
            yield "retry", f"reruns={count}"
        for flag, count in RETRY.findall(line):
            yield "retry", flag.strip().rstrip("=") + " " + count
        for flag in re.findall(r"--rerun-failed\b", line):
            yield "retry", flag
        for timeout, flag, value in LIMIT.findall(line):
            yield "time", f"{flag or 'TIMEOUT'}={timeout or value}"


def count(texts):
    cases = {check: defaultdict(Counter) for check in ("time", "retry", "driver", "skip")}

    def record(name, check, detail):
        if check != "driver" or not name.startswith("tests/interface/"):
            cases[check][detail][name] += 1

    python, browser = {}, {}
    for name, source in texts:
        path = PurePosixPath(name)
        if path.suffix == ".py":
            python[name] = source
            for check, detail in python_cases(name, source):
                record(name, check, detail)
        elif path.suffix in WEB:
            browser[name] = source
            for _, script in DRIVER_ASSIGNMENT.findall(strip_comments(source)):
                for check, detail in pointer_steps(script):
                    record(name, check, detail)
        elif path.suffix in NATIVE:
            for check, detail in native_cases(source):
                record(name, check, detail)
        else:
            for check, detail in setup_cases(source):
                record(name, check, detail)
    for name, detail in python_sleeps(python):
        record(name, "time", detail)
    for name, check, detail in browser_cases(browser):
        record(name, check, detail)
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", help="base commit (default: merge base with origin/main)")
    args = parser.parse_args()
    root = Path(".")
    try:
        commit = git_base.resolve(root, args.base, "Test design checks")
        then = count(git_base.base_texts(root, commit, reads))
        now = count(git_base.tree_texts(root, reads))
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    errors = []
    for check, counts in now.items():
        total = sum(files.total() for files in counts.values())
        paths = {path for files in counts.values() for path in files}
        print(f"{check}: {total} cases in {len(paths)} files")
        for detail, current, base, gained in git_base.growth(counts, then[check]):
            errors.append(
                f"{check}: {detail}: {current} uses, {base} at {commit[:12]}. More uses in: {', '.join(gained)}"
            )
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
