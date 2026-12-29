"""Report the layer, targets, tests and documentation of checkout modules.

One process reads the source tree and configured build metadata once per
invocation. A missing build leaves the source results available. Invalid
metadata or a failed inventory command stops the report with a diagnostic.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path

# A direct script call needs the checkout root to import the layout and reference checks.
if str(Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.boundaries import check_layout as layout
from tools.docs import check_doc_references as docs
from tools.navigation.code_lookup import build_folder, checkout

# Each npm workspace of the root package.json runs the tests that it holds.
WORKSPACES = {Path("sdk/js"), Path("web")}


@dataclass
class Module:
    path: Path
    targets: set[str] = field(default_factory=set)
    tests: dict[str, str] = field(default_factory=dict)
    pages: set[str] = field(default_factory=set)

    def report(self, configured):
        return {
            "module": self.path.as_posix(),
            "layer": self.path.parts[1] if self.path.parts[0] == "src" else None,
            "targets": sorted(self.targets) if configured else None,
            "tests": [{"name": name, "command": command} for name, command in sorted(self.tests.items())],
            "pages": sorted(self.pages),
        }


def module_path(file, layers):
    # Test Structure places the CLI at the layer root and each device adapter
    # one folder below the device module. Other native modules sit below a layer.
    match file.parts:
        case ("src", layer, *rest) if layer in layers:
            if layer == "cli" or len(rest) == 1:
                return Path("src", layer)
            folder = Path(*file.parts[:4])
            return folder if folder in layout.ADAPTERS else Path(*file.parts[:3])
        # Packages and examples have separate builds. Web and tools each share a suite across folders.
        case ("sdk" | "examples", name, *_):
            return Path(file.parts[0], name)
        case ("web" | "tools", *_):
            return Path(file.parts[0])
        case ("tests", kind, *_):
            return Path("tests", kind)
    return None


def members(root):
    # Include new files before commit, but leave out ignored builds and dependencies.
    names = subprocess.check_output(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z", "--",
         "src", "sdk", "examples", "tools", "tests", "web"], cwd=root,
    )
    for name in names.split(b"\0"):
        file = Path(os.fsdecode(name))
        if name and (root / file).is_file():
            yield file


def containing_folder(modules, path):
    return next((parent for parent in (path, *path.parents) if parent in modules), None)


def select(modules, path):
    folder = containing_folder(modules, path)
    if folder:
        return modules[folder]
    # A short name can select a module only when its basename is unique.
    matches = [module for folder, module in modules.items() if folder.name == str(path)]
    if not matches:
        raise ValueError(f"No module for {path}")
    if len(matches) > 1:
        raise ValueError(f"Ambiguous module {path}. Use one of " + ", ".join(sorted(str(m.path) for m in matches)))
    return matches[0]


def add_pages(root, modules):
    excluded = docs.excluded_docs(root)
    for page in (root / "docs").rglob("*.md"):
        relative = page.relative_to(root).as_posix()
        if relative in excluded:
            continue
        for _, line in docs.outside_fences(page.read_text(encoding="utf-8")):
            # Registry tables can name files in plain prose. The reference
            # checker also accepts documented templates below a real module.
            tokens = docs.INLINE_CODE_RE.findall(line) + docs.strip_inline_code(line).split()
            for word in tokens:
                token = word.strip(".,()")
                if not token.startswith(docs.REPO_PREFIXES) or docs.check_repo_path(root, token):
                    continue
                # Line numbers and anchors identify locations inside the same file.
                folder = containing_folder(modules, Path(re.split(r"[:#]", token, maxsplit=1)[0]))
                if folder:
                    modules[folder].pages.add(relative)


def compile_targets(root, files, entries):
    # The Ninja and Makefile generators put each object in CMakeFiles/<target>.dir.
    owners = defaultdict(set)
    for entry in entries:
        source = Path(os.path.normpath(Path(entry["directory"], entry["file"])))
        if not source.is_relative_to(root):
            continue
        path = source.relative_to(root)
        match = re.search(r"(?:^|/)CMakeFiles/([^/]+)\.dir/", Path(entry["output"]).as_posix())
        if path in files and match:
            target = match[1]
            module = files[path]
            module.targets.add(target)
            owners[target].add(module.path)
    return owners


def registered_commands(folder):
    # CTest leaves out the command of a test until its executable exists. These files hold each command.
    commands = {}
    file = folder / "CTestTestfile.cmake"
    if file.is_file():
        text = file.read_text(encoding="utf-8")
        # CMake quotes some names with brackets and puts child registrations in separate files.
        for bracketed, plain, arguments in re.findall(
                r"^add_test\((?:\[=*\[(.*?)\]=*\]|(\S+)) (.*)\)$", text, re.MULTILINE):
            commands[bracketed or plain] = shlex.split(arguments)
        for name in re.findall(r'^subdirs\("(.*)"\)$', text, re.MULTILINE):
            commands.update(registered_commands(folder / name))
    return commands


def add_registered_commands(build, tests):
    commands = registered_commands(build)
    for test in tests:
        if not test.get("command"):
            test["command"] = commands.get(test["name"], [])


def add_ctest(root, build, inventory, modules, owners, files):
    graph = inventory["backtraceGraph"]
    for test in inventory["tests"]:
        name = test["name"]
        folders = set()
        # The backtrace includes both add_test in a shared CMake helper and
        # the module that called it, even before the test executable exists.
        node = test.get("backtrace")
        while node is not None:
            frame = graph["nodes"][node]
            file = Path(graph["files"][frame["file"]])
            if file.is_relative_to(root):
                folder = containing_folder(modules, file.relative_to(root))
                # Shared layer lists call many modules. Only the CLI is itself a layer-root module.
                if folder and (folder.parts[0] != "src" or len(folder.parts) > 2 or folder.name == "cli"):
                    folders.add(folder)
            node = frame.get("parent")
        # Central registrations use test binaries or pass a script to an interpreter.
        command = test.get("command", [])
        if command:
            # CMake target names omit the executable suffix. An interpreter precedes its script and data.
            folders.update(owners.get(Path(command[0]).name.removesuffix(".exe"), ()))
            for argument in command:
                driver = Path(argument)
                if driver.is_relative_to(root) and driver.relative_to(root) in files:
                    folders.add(files[driver.relative_to(root)].path)
                    break
        # The CLI and device suites register one name per case or adapter
        # outside their source folder, in the CMake files of their test drivers.
        if name.startswith("caliper_cli_") and Path("src/cli") in modules:
            folders.add(Path("src/cli"))
        for adapter in layout.ADAPTERS:
            if adapter in modules and name == f"caliper_device_{adapter.name}":
                folders.add(adapter)
        # CTest treats -R as a regular expression. Select exactly one name even if it contains dots.
        run = shlex.join(["ctest", "--test-dir", os.path.relpath(build, root), "-R", f"^{re.escape(name)}$"])
        for folder in folders:
            modules[folder].tests[name] = run


def source_tests(files, modules):
    for file, module in files.items():
        name = file.as_posix()
        if module.path in WORKSPACES and file.match("*.spec.ts"):
            # npm runs the browser script in the selected workspace. The spec path starts there.
            spec = file.relative_to(module.path).as_posix()
            module.tests[name] = shlex.join(["npm", "run", "test:browser", "-w", module.path.as_posix(), "--", spec])
        elif module.path in WORKSPACES and file.match("*.node.ts"):
            # The Node runner of a workspace takes no file.
            module.tests[name] = shlex.join(["npm", "test", "-w", module.path.as_posix()])
        elif "tests" in file.parts and (file.match("test_*.py") or file.match("*_test.py")):
            # Install probes and the loader host need arguments from their CTest registrations.
            if file.is_relative_to("tests/install") or file == Path("src/core/loaders/tests/test_loader_host.py"):
                continue
            if file == Path("tests/commands/tools/test_generate.py"):
                # The Shaders job builds this release executable before it runs the generator tests.
                run = f"python3 {name} --driver tools/shaders/naga-driver/target/release/caliper-naga-driver"
            else:
                # Use the checkout package and the concise single-file pytest command from Testing.
                run = "PYTHONPATH=sdk/python " + shlex.join(["python3", "-m", "pytest", "-q", name])
            # Tool tests live in the cross-module command tree but also exercise tools directly.
            if file.is_relative_to("tests/commands/tools") and Path("tools") in modules:
                modules[Path("tools")].tests[name] = run
            module.tests[name] = run


def module_map(root):
    layers = layout.layers((root / layout.ARCHITECTURE).read_text(encoding="utf-8"))
    modules = {}
    files = {}
    for file in members(root):
        # Shader sources belong to modules even when the native build omits them.
        if file.suffix not in layout.SOURCES | {".wgsl", ".comp"}:
            continue
        folder = module_path(file, layers)
        if folder:
            files[file] = modules.setdefault(folder, Module(folder))
    add_pages(root, modules)
    source_tests(files, modules)
    build = build_folder(root)
    database = build / "compile_commands.json"
    if not database.is_file():
        return modules, False
    owners = compile_targets(root, files, json.loads(database.read_text(encoding="utf-8")))
    for adapter in layout.ADAPTERS:
        if adapter in modules and adapter.parent in modules:
            # The device module includes the targets of its registered adapters.
            modules[adapter.parent].targets.update(modules[adapter].targets)
    if (build / "CTestTestfile.cmake").is_file():
        # An IDE may supply CTest without putting it on the shell search path.
        cache = build / "CMakeCache.txt"
        lines = cache.read_text(encoding="utf-8").splitlines() if cache.exists() else []
        ctest = next((line.split("=", 1)[1] for line in lines if line.startswith("CMAKE_CTEST_COMMAND:")), "ctest")
        # The JSON inventory supplies registration backtraces without running the tests.
        inventory = json.loads(subprocess.check_output([ctest, "--show-only=json-v1"], cwd=build))
        add_registered_commands(build, inventory["tests"])
        add_ctest(root, build, inventory, modules, owners, files)
    return modules, True


def display(row):
    print(f"Module: {row['module']}")
    print("Layer:", row["layer"] or "outside src/")
    if row["targets"] is None:
        print("No configured build. Targets and CTest entries are unavailable.")
    else:
        print("Targets:", ", ".join(row["targets"]) or "none")
    print("Tests:" if row["tests"] else "Tests: none")
    for test in row["tests"]:
        print(f"  {test['name']}  {test['command']}")
    print("Pages:", ", ".join(row["pages"]) or "none")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    show = commands.add_parser("show", help="Show a source path or a unique module name")
    show.add_argument("path", type=Path)
    show.add_argument("--json", action="store_true")
    commands.add_parser("all").add_argument("--json", action="store_true")
    args = parser.parse_args()
    root = checkout(Path.cwd())
    if args.command == "show":
        path = args.path
        if path.exists():
            path = path.resolve().relative_to(root)
        elif len(path.parts) > 1 and not (root / path).exists():
            raise ValueError(f"No such path: {path}")
    modules, configured = module_map(root)
    if args.command == "show":
        rows = [select(modules, path).report(configured)]
    else:
        rows = [modules[path].report(configured) for path in sorted(modules)]
    if args.json:
        # Scripts receive one module for show and a list for all.
        print(json.dumps(rows[0] if args.command == "show" else rows))
    else:
        for row in rows:
            display(row)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
