"""Check the tracked layer folders and test locations against the development references."""

import argparse
import ast
import os
import re
import subprocess
import sys
from pathlib import Path

if __package__:
    from .native_source import SOURCE_SUFFIXES, STRING_LITERAL, strip_comments
else:
    from native_source import SOURCE_SUFFIXES, STRING_LITERAL, strip_comments
if str(Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.registry.registry_devices import adapter_folders  # noqa: E402

WEB = {".ts", ".js", ".mjs", ".cjs", ".tsx"}
SOURCES = SOURCE_SUFFIXES | WEB | {".py", ".rs", ".sh", ".cmake"}
ARCHITECTURE = Path("docs/development/system-architecture.md")
ADAPTERS = adapter_folders()


def layers(text):
    # Only the first table under Layers describes src/. The next one covers other roots.
    section = ("\n" + text).partition("\n## Layers\n")[2].split("\n## ", 1)[0]
    table = re.search(r"^\| Layer \| Holds \| Can Use \|\n\|[-| :]+\|\n((?:\|.*\n?)+)", section, re.MULTILINE)
    if not table:
        raise ValueError(f"{ARCHITECTURE}: missing Layers table")
    names = set()
    for row in table[1].splitlines():
        match = re.fullmatch(r"\|\s*`([^`/]+)`\s*\|.+\|.+\|", row)
        if not match or match[1] in names:
            raise ValueError(f"{ARCHITECTURE}: invalid Layers row {row}")
        names.add(match[1])
    return names


def check_layers(files, expected):
    actual = {p.parts[1] for p in files if p.parts[0] == "src" and len(p.parts) > 2}
    for layer in sorted(expected - actual):
        yield f"src/{layer}/: missing layer from the Layers table"
    for layer in sorted(actual - expected):
        yield f"src/{layer}/: extra folder outside the Layers table"


def allowed(path, expected, files):
    # Testing, Test Structure. Module tests include the native packages and examples.
    match path.parts[:-1]:
        case ("tests", "commands" | "interface" | "acceptance" | "install", *_):
            return True
        case ("src", layer, module, "tests", *_) if module != "tests":
            return layer in expected
        case ("src", "compute", "device", adapter, "tests", *_):
            return "compute" in expected and Path("src/compute/device", adapter) in ADAPTERS
        case ("src", layer, "tests", *_):
            # A layer can be one module. Its platform files implement that same module.
            folders = {p.parts[2] for p in files if p.parts[:2] == ("src", layer) and len(p.parts) > 3}
            return layer in expected and folders <= {"tests", "platform"}
        case ("sdk", "python" | "js" | "instrument" | "cpp", "tests", *_):
            return True
        case ("examples", module, "tests", *_):
            return Path("examples", module, "CMakeLists.txt") in files
        case ("web", "test", *_) | ("web", "wasm", "test", *_):
            return True
    return False


def registered_drivers(path, text):
    # CTest drivers need no test functions. Read their command, not helper arguments
    # such as -DCHECK, and resolve paths relative to the CMake file that declares it.
    text = re.sub(r"(?m)#.*", "", text)
    executables = dict(re.findall(r'\badd_executable\(\s*([\w-]+)\s+"?([^\s")]+)', text, re.IGNORECASE))
    for command in re.findall(r"\badd_test\s*\(([^)]*)\)", text, re.IGNORECASE):
        if "-E echo" in command:  # A skip notice can mention a script without running it.
            continue
        script = re.search(r'(?:^|\s)"?([^\s"]+\.(?:cmake|py|sh|mjs))"?(?=\s|$)', command)
        if script:
            name = script[1]
        else:
            # Standalone checks such as Vulkan run a binary directly, with no test framework.
            # Test targets take arguments too. A tool invoked with CLI options
            # (for example, a screenshot command) is the subject of the test.
            target = re.search(r'\bCOMMAND\s+([\w-]+_tests\b|[\w-]+(?=\s*$))', command)
            if not target or target[1] not in executables:
                continue
            name = executables[target[1]]
        if name.startswith(("${CMAKE_SOURCE_DIR}/", "${PROJECT_SOURCE_DIR}/")):
            name = name.split("/", 1)[1]
        else:
            name = path.parent / re.sub(r"^\$\{\w+\}/", "", name)
        yield Path(os.path.normpath(name))


def standalone_rust_case(text):
    # Rust compiles an inline #[cfg(test)] module only for the test harness.
    # Track its braces because the same file can also declare cases outside it.
    text = STRING_LITERAL.sub("", strip_comments(text))
    depth = 0
    inline = None
    for token in re.finditer(
        r"#\s*\[\s*cfg\s*\(\s*test\s*\)\s*\]\s*(?:pub\s+)?mod\s+\w+\s*\{"
        r"|#\s*\[\s*test\s*\]|[{}]", text
    ):
        if token[0].endswith("{"):
            depth += 1
            if token[0].startswith("#") and inline is None:
                inline = depth
        elif token[0] == "}":
            if depth == inline:
                inline = None
            depth -= 1
        elif inline is None:
            return True
    return False


def case_kind(path, text, registered):
    suffix = path.suffix
    if suffix == ".py":
        # The package workflow and the hub also run standalone Python suites.
        if path.match("test_*.py") or path.match("*_test.py") or path.match("acceptance_*.py") or path.name == "e2e.py":
            return "Python test file"
        for node in ast.walk(ast.parse(text, filename=str(path))):
            if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) and node.name.startswith("test"):
                return "Python test case"
    if suffix in SOURCE_SUFFIXES:
        # A doctest main or a fixture header alone registers no case.
        text = STRING_LITERAL.sub("", strip_comments(text))
        if re.search(r"\b(?:DOCTEST_)?(?:TEST_CASE\w*|SCENARIO\w*)\s*\(", text):
            return "doctest case"
        if path.match("*_c_check.c"):
            return "C compile check"
        if registered and re.search(r"\bint\s+main\s*\(", text):
            # A runner delegates to doctest. A standalone main performs its own checks.
            if re.search(r"\bdoctest::Context\s+(\w+)\b.*?\b\1\s*\.\s*run\s*\(", text, re.DOTALL):
                return None
            return "native test executable"
    elif suffix in {".sh", ".cmake"} and path.stem.startswith("test_"):
        return "test script"
    elif registered:
        # A script that takes the tree to check as an option is a check tool.
        # CTest can run it on this tree, and its own tests are separate.
        if suffix == ".py" and re.search(r"""\badd_argument\(\s*["']--root["']""", text):
            return None
        return "CTest driver"
    if suffix == ".rs" and standalone_rust_case(text):
        return "Rust test case"
    # Playwright takes a title and a callback. A method named test(value) is not a case.
    if suffix in WEB and (
        path.stem.endswith((".spec", ".node", ".test")) or re.search(
            r"""(?m)(?:^|[;{}])\s*test(?:\.\w+)*\s*\(\s*['"`]|\bfrom ['"]node:test['"]|\bchromium\.launch\(""",
            text,
        )
    ):
        return "browser or Node test"
    return None


def check_tests(files, expected):
    drivers = set()
    for path in files:
        if path.name == "CMakeLists.txt" or path.suffix == ".cmake":
            drivers.update(registered_drivers(path, path.read_text(encoding="utf-8")))
    found = False
    for path in sorted(files):
        if path.suffix not in SOURCES:
            continue
        kind = case_kind(path, path.read_text(encoding="utf-8"), path in drivers)
        if kind:
            found = True
            if not allowed(path, expected, files):
                yield f"{path}: {kind} outside the folders in Testing, Test Structure"
    if not found:
        yield "No tracked test cases found for the Test Structure comparison"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("check", choices=("layers", "tests"))
    args = parser.parse_args()
    # CI checks the merge checkout. Untracked build folders must not create layers.
    tracked = subprocess.check_output(["git", "ls-files", "-z"])
    files = {Path(os.fsdecode(name)) for name in tracked.split(b"\0") if name}
    if ARCHITECTURE not in files:
        raise ValueError(f"missing tracked {ARCHITECTURE}")
    expected = layers(ARCHITECTURE.read_text(encoding="utf-8"))
    check = check_layers if args.check == "layers" else check_tests
    errors = list(check(files, expected))
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, SyntaxError, subprocess.CalledProcessError) as error:
        sys.exit(f"Layout check failed: {error}")
