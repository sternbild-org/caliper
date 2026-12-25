"""Compare test design violations in Git and the working tree without running test code."""

import argparse
import ast
from collections import Counter, defaultdict
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from tools import git_base
from tools.native_source import SOURCE_SUFFIXES, STRING_LITERAL, strip_comments

CHECKS = ("time", "retry", "driver", "skip", "raw-read")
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


def driver_wait_steps(text):
    """Count scripted driver wait <frames> steps in a semicolon-delimited script."""
    driver, _, script = text.partition("=")
    if driver not in DRIVERS:
        script = text
    for step in script.split(";"):
        words = step.split()
        if len(words) == 2 and words[0] == "wait" and words[1].isdigit() and int(words[1]) > 0:
            yield "raw-read", f"driver wait {words[1]}"


def reads(name):
    # test_check_test_design.py holds synthetic violation fixtures for every scan.
    if name == "tests/commands/tools/test_check_test_design.py":
        return False
    path = PurePosixPath(name)
    if path.name in SETUP or path.name.startswith("playwright.config.") or name == "tools/sanitize.sh":
        return True
    if path.parts[0] == ".github":
        return path.suffix in {".yml", ".yaml", ".sh", ".ps1", ".py"}
    if path.suffix == ".cmake":
        return True
    return ("tests" in path.parts or "test" in path.parts) and path.suffix in (
        SOURCE_SUFFIXES | WEB | {".py", ".sh", ".ps1", ".rs", ".ini", ".toml", ".yml", ".yaml"}
    )


def find_ruff():
    found = shutil.which("ruff")
    if found:
        return found
    sibling = Path(sys.executable).resolve().parent / "ruff"
    if sibling.is_file():
        return str(sibling)
    return "ruff"


def python_sleeps(files):
    # Ruff resolves imports and their aliases independently for each module.
    apis = ("time.sleep", "asyncio.sleep")
    banned = ", ".join(f'"{api}" = {{msg = "Wait for the event"}}' for api in apis)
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
                find_ruff(),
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
            for api in apis:
                if api in hit["message"]:
                    yield name, api
                    break
            else:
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
            assembled = "".join(
                part.value if isinstance(part, ast.Constant) else "{}" for part in node.values
            )
            yield from pointer_steps(assembled)
            yield from driver_wait_steps(assembled)
        if isinstance(node, ast.Name):
            value = node.id
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            value = node.value.partition("=")[0]
            if node not in fragments:
                yield from pointer_steps(node.value)
                yield from driver_wait_steps(node.value)
        elif isinstance(node, ast.Attribute):
            value = node.attr
            if node.attr == "flaky" and (
                (isinstance(node.value, ast.Attribute) and node.value.attr == "mark")
                or (isinstance(node.value, ast.Name) and node.value.id == "mark")
            ):
                yield "retry", "pytest.mark.flaky"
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
DURATION_RE = re.compile(DURATION)
WAIT_CALL = re.compile(r"\b(wait_for|wait_until|try_\w+_for)\s*\(")
SCALED_WAIT_CALL = re.compile(r"\bscaled_wait\s*\(")
DEADLINE = re.compile(r"\bnow\s*\(\s*\)\s*\+\s*(" + DURATION + r")")

# A C++ script can span adjacent literals or use a raw string delimiter.
CPP_STRING = re.compile(r'R"(\w*)\((.*?)\)\1"|' + STRING_LITERAL.pattern, re.DOTALL)
CHAR_LITERAL = re.compile(r"'(?:\\.|[^'\\\n])*'")

FUNC_DEF_AFTER = re.compile(
    r"\s*(?:(?:const|volatile|noexcept(?:\s*\([^)]*\))?|override|final|&|&&)\s*)*(?:->\s*[^{;]+)?\{"
)
FUNC_DECL_BEFORE = re.compile(r"(?:^|[\s;{}])(?:[A-Za-z_]\w*(?:::[A-Za-z_]\w*)*(?:<[^>]+>)?[*&\s]+)+$")
CONTROL_WORDS = {"return", "co_return", "co_await", "co_yield", "throw", "else", "do", "case"}

# Fixed-count C++ frame loops and frame-pump helpers.
PUMP_FRAMES = re.compile(r"\b((?:pump|step|run|draw|render|advance|tick)_frames)\s*\(")
FRAME_CALL = re.compile(
    r"\b(?:frame|draw|render|tick|step|poll|drain|present|NewFrame|Render|glfwPollEvents"
    r"|new_frame|begin_frame|end_frame|step_frame|draw_frame|render_frame|run_frame|pump_frame"
    r"|frame_once|run_panel_frame|draw_host_frame|render_runtime_frame|vk_draw_frame|caliper_core_frame"
    r"|render_step|caliper_core_live_poll|poll_events|drain_events|drain_queue)\s*\("
)
FIXED_BOUND_COND = re.compile(
    r"^\s*(?:[A-Za-z_]\w*\s*(?:<=?|!=)\s*(?:[1-9]\d*(?:[uUlL]+)?|[A-Za-z_]\w*)"
    r"|(?:[1-9]\d*(?:[uUlL]+)?|[A-Za-z_]\w*)\s*(?:>=?|!=)\s*[A-Za-z_]\w*)\s*$"
)


def balanced_end(code, open_pos, open_ch, close_ch):
    depth = 0
    for pos in range(open_pos, len(code)):
        ch = code[pos]
        if ch == open_ch:
            depth += 1
        elif ch == close_ch:
            depth -= 1
            if depth == 0:
                return pos
    return None


def split_top_level(text, sep):
    parts = []
    start = 0
    parens = braces = brackets = 0
    for pos, ch in enumerate(text):
        if ch == "(":
            parens += 1
        elif ch == ")":
            parens = max(0, parens - 1)
        elif ch == "{":
            braces += 1
        elif ch == "}":
            braces = max(0, braces - 1)
        elif ch == "[":
            brackets += 1
        elif ch == "]":
            brackets = max(0, brackets - 1)
        elif ch == sep and parens == braces == brackets == 0:
            parts.append(text[start:pos])
            start = pos + 1
    parts.append(text[start:])
    return parts


def is_cpp_func_header(code, match_start, close_paren):
    after = code[close_paren + 1 :]
    if FUNC_DEF_AFTER.match(after):
        return True
    if not re.match(r"\s*(?:const\s*)?(?:noexcept\s*)?(?:override\s*)?(?:=\s*0\s*)?;", after):
        return False
    line_start = code.rfind("\n", 0, match_start) + 1
    prefix = code[line_start:match_start]
    if prefix.rstrip().endswith((".", "->", "::")):
        return False
    tokens = re.findall(r"[A-Za-z_]\w*", prefix)
    if not tokens or tokens[-1] in CONTROL_WORDS:
        return False
    return bool(FUNC_DECL_BEFORE.search(prefix))


def extract_stmt_body(code, pos):
    n = len(code)
    while pos < n and code[pos].isspace():
        pos += 1
    if pos >= n:
        return None
    if code[pos] == "{":
        end = balanced_end(code, pos, "{", "}")
        return code[pos + 1 : end] if end is not None else None
    parens = braces = brackets = 0
    for i in range(pos, n):
        ch = code[i]
        if ch == "(":
            parens += 1
        elif ch == ")":
            parens = max(0, parens - 1)
        elif ch == "{":
            braces += 1
        elif ch == "}":
            braces -= 1
            if braces == 0 and parens == 0 and brackets == 0:
                return code[pos : i + 1]
        elif ch == "[":
            brackets += 1
        elif ch == "]":
            brackets = max(0, brackets - 1)
        elif ch == ";" and parens == braces == brackets == 0:
            return code[pos : i + 1]
    return None


def mask_nested_lambdas(body):
    out = list(body)
    pos = 0
    n = len(body)
    while pos < n:
        if body[pos] == "[":
            end_br = balanced_end(body, pos, "[", "]")
            if end_br is not None:
                cur = end_br + 1
                while cur < n and body[cur].isspace():
                    cur += 1
                if cur < n and body[cur] == "(":
                    end_p = balanced_end(body, cur, "(", ")")
                    if end_p is not None:
                        cur = end_p + 1
                # Skip optional mutable / constexpr / noexcept / trailing return before '{'.
                m = re.match(r"\s*(?:(?:mutable|constexpr|noexcept)\s*)*(?:->\s*[^{;]+)?\{", body[cur:])
                if m:
                    brace_pos = cur + m.end() - 1
                    end_brace = balanced_end(body, brace_pos, "{", "}")
                    if end_brace is not None:
                        for i in range(brace_pos + 1, end_brace):
                            if out[i] != "\n":
                                out[i] = " "
                        pos = end_brace + 1
                        continue
        pos += 1
    return "".join(out)


def mask_nested_loops(body):
    out = list(body)
    for match in re.finditer(r"\b(for|while|switch)\s*\(", body):
        end_p = balanced_end(body, match.end() - 1, "(", ")")
        if end_p is None:
            continue
        sub = extract_stmt_body(body, end_p + 1)
        if sub is None:
            continue
        start = body.find(sub, end_p + 1)
        if start == -1:
            continue
        for i in range(start, start + len(sub)):
            if out[i] != "\n":
                out[i] = " "
    return "".join(out)


def cpp_fixed_frame_loops(code):
    for match in PUMP_FRAMES.finditer(code):
        close_paren = balanced_end(code, match.end() - 1, "(", ")")
        if close_paren is not None and not is_cpp_func_header(code, match.start(), close_paren):
            yield "raw-read", match.group(1)
    for match in re.finditer(r"\bfor\s*\(", code):
        close_paren = balanced_end(code, match.end() - 1, "(", ")")
        if close_paren is None:
            continue
        parts = split_top_level(code[match.end() : close_paren], ";")
        if len(parts) != 3:
            continue
        cond = parts[1]
        if not FIXED_BOUND_COND.match(cond):
            continue
        body = extract_stmt_body(code, close_paren + 1)
        if not body:
            continue
        no_lambdas = mask_nested_lambdas(body)
        if re.search(r"\b(?:return|goto)\b", no_lambdas):
            continue
        if re.search(r"\bbreak\b", mask_nested_loops(no_lambdas)):
            continue
        if FRAME_CALL.search(no_lambdas):
            yield "raw-read", "fixed-frame-loop"


def native_strings(source):
    end, parts = 0, []
    for match in CPP_STRING.finditer(source):
        if parts and source[end : match.start()].strip():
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
        yield from driver_wait_steps(literal)
    for message in BARE_SKIP.findall(source):
        yield "skip", message.strip()
    code = CHAR_LITERAL.sub("' '", CPP_STRING.sub(" ", source))
    for identifier, driver in CPP_DRIVERS.items():
        for _ in re.finditer(rf"\b{identifier}\b", code):
            yield "driver", driver
    for _ in re.finditer(r"(?:\.|->)sleep_ms\s*\(", code):
        yield "time", "sleep_ms"
    for match in SCALED_WAIT_CALL.finditer(code):
        close_paren = balanced_end(code, match.end() - 1, "(", ")")
        if close_paren is None or is_cpp_func_header(code, match.start(), close_paren):
            continue
        arg = " ".join(code[match.end() : close_paren].split())
        yield "time", f"scaled_wait({arg})"
    for timeout in re.findall(r"\bpoll\s*\([^,;]+,[^,;]+,\s*([1-9]\d*)\s*\)", code):
        yield "time", f"poll({timeout})"
    for call in SLEEP.findall(code):
        yield "time", call
    for match in WAIT_CALL.finditer(code):
        close_paren = balanced_end(code, match.end() - 1, "(", ")")
        if close_paren is None or is_cpp_func_header(code, match.start(), close_paren):
            continue
        call = match.group(1)
        args = split_top_level(code[match.end() : close_paren], ",")
        timed = False
        for arg in args:
            duration = DURATION_RE.search(arg)
            if duration:
                yield "time", call + " " + "".join(duration.group(0).split())
                timed = True
                break
            if SCALED_WAIT_CALL.search(arg):
                yield "time", f"{call} scaled_wait"
                timed = True
                break
        if not timed and call in {"wait_for", "wait_until"}:
            yield "raw-read", call
    for duration in DEADLINE.findall(code):
        yield "time", "deadline " + "".join(duration.split())
    yield from cpp_fixed_frame_loops(code)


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
    r"(--repeat(?:=|\s+)(?:until-pass|after-timeout):|--repeat-until-pass(?:=|\s+)|"
    r"--(?:reruns|retries|retry-times|retry-failed)(?:=|\s+))"
    r"([1-9]\d*|\$\S+)"
)
# A CTest timeout of zero disables the timeout.
LIMIT = re.compile(
    r"\bTIMEOUT\s+([1-9]\d*)\b|(--limit-s|--timeout)(?:\s+|=)([1-9]\d*(?:\.\d+)?|0\.\d*[1-9]\d*)"
)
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
            yield from driver_wait_steps(script)
        for count in re.findall(r"\breruns\s*=\s*([1-9]\d*)", line):
            yield "retry", f"reruns={count}"
        for flag, count in RETRY.findall(line):
            yield "retry", flag.strip().rstrip("=") + " " + count
        for flag in re.findall(r"--rerun-failed\b", line):
            yield "retry", flag
        for timeout, flag, value in LIMIT.findall(line):
            yield "time", f"{flag or 'TIMEOUT'}={timeout or value}"


def count(texts):
    cases = {check: defaultdict(Counter) for check in CHECKS}

    def record(name, check, detail):
        if check == "driver" and name.startswith("tests/interface/"):
            return
        if check == "raw-read" and name.startswith("tests/support/"):
            return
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
                for check, detail in driver_wait_steps(script):
                    record(name, check, detail)
        elif path.suffix in SOURCE_SUFFIXES:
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


def file_growth(now, then):
    """Yield (path, form, current, base) for every (path, form) whose count rose."""
    pairs = sorted({(path, form) for form, files in now.items() for path in files})
    for path, form in pairs:
        current = now[form][path]
        base = then.get(form, Counter())[path]
        if current > base:
            yield path, form, current, base


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", help="base commit (default: merge base with origin/main)")
    parser.add_argument("--list", action="store_true", help="list every current case by check, file and form")
    args = parser.parse_args()
    root = Path(".")
    try:
        if args.list:
            now = count(git_base.tree_texts(root, reads))
            for check, counts in now.items():
                entries = sorted(
                    (path, form, uses)
                    for form, files in counts.items()
                    for path, uses in files.items()
                )
                for path, form, uses in entries:
                    print(f"{check}: {path}: {form}: {uses}")
                total = sum(files.total() for files in counts.values())
                paths = {path for files in counts.values() for path in files}
                print(f"{check}: {total} cases in {len(paths)} files")
            return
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
        for path, form, current, base in file_growth(counts, then[check]):
            errors.append(f"{check}: {path}: {form}: {current} uses, {base} at {commit[:12]}")
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
