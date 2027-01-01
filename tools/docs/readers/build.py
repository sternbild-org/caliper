"""Read build declarations for the documentation without running a configure.

Each read owns its data. Invalid declarations raise ValueError.
"""

import json
import re
import tomllib
from pathlib import Path

from tools.docs import check_api_reference
from tools.docs import generate_packages_reference as packages
from tools.docs.readers import Table


def declarations(path: Path, command: str):
    """Only top-level options and cache entries with literal defaults supply table rows."""
    source = packages._strip_cmake_comments(path.read_text(encoding="utf-8"))
    # A declaration inside a block can depend on the build configuration or a caller.
    depth = 0
    scope = r"if|foreach|while|function|macro|block"
    opening = rf"^[ \t]*((?:end)?(?:{scope})|{command})\s*\("
    arguments = re.compile(r'((?:"(?:\\.|[^"\\])*"|[^()"])*)\)')
    for match in re.finditer(opening, source, re.M | re.I):
        name = match[1].lower()
        if name != command:
            depth += -1 if name.startswith("end") else 1
            continue
        if depth:
            continue
        # Parentheses inside quotes are literal. A nested call cannot supply a literal default.
        args = arguments.match(source, match.end())
        if not args:
            continue
        values = [quoted or plain for quoted, plain in packages.TOKEN_RE.findall(args[1])]
        if name == "option":
            # Only the name and default appear in the table. The middle argument is help text.
            key, _, default = values
        # A single initial value precedes CACHE. FORCE can replace a value that the user supplied.
        elif values[2:3] == ["CACHE"] and "FORCE" not in values:
            key, default = values[:2]
        else:
            continue
        # Variable references and generator expressions depend on the build context.
        if "$" not in key and "$" not in default:
            yield key, default


def presets(root: Path) -> Table:
    source = "CMakePresets.json"
    entries = json.loads((root / source).read_text(encoding="utf-8"))["configurePresets"]
    by_name = {entry["name"]: entry for entry in entries}
    if len(by_name) != len(entries):
        raise ValueError(f"{source}: duplicate configure preset")

    def resolve(name, ancestors=()):
        if name in ancestors:
            raise ValueError(f"{source}: inheritance cycle at {name}")
        if name not in by_name:
            raise ValueError(f"{source}: unknown parent {name}")
        entry = by_name[name]
        parents = entry.get("inherits", [])
        if isinstance(parents, str):
            parents = [parents]
        # CMake gives the first parent precedence. The child overrides both
        # individual cache entries and inherited fields such as binaryDir.
        fields, cache = {}, {}
        for parent in reversed(parents):
            inherited, variables = resolve(parent, (*ancestors, name))
            fields.update(inherited)
            cache.update(variables)
        fields.update(entry)
        cache.update(entry.get("cacheVariables", {}))
        return fields, cache

    rows = []
    for name, entry in by_name.items():
        fields, cache = resolve(name)
        if entry.get("hidden"):
            continue
        directory = fields["binaryDir"].removeprefix("${sourceDir}/")
        # A null entry cancels the inherited variable.
        variables = {key: value for key, value in cache.items() if value is not None}
        if not all(isinstance(value, str) for value in variables.values()):
            raise ValueError(f"{source}: expected string cache values in {name}")
        kind = variables.pop("CMAKE_BUILD_TYPE")
        overrides = ", ".join(f"{key}={value}" for key, value in variables.items())
        rows.append((name, fields["generator"], directory, kind, overrides))
    columns = ("Preset", "Generator", "Build Directory", "Build Type", "Cache Variables")
    return Table(columns, rows, [source], code=columns)


def workflows(root: Path) -> Table:
    import yaml

    sources, rows = [], []
    for path in sorted((root / ".github/workflows").iterdir()):
        if path.suffix not in {".yml", ".yaml"}:
            continue
        relative = path.relative_to(root)
        sources.append(relative)
        # BaseLoader keeps the YAML key "on" as text.
        workflow = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        events = workflow["on"]
        triggers = {events} if isinstance(events, str) else set(events)
        if triggers != {"workflow_call"}:
            rows.append((workflow["name"], relative.as_posix()))
    return Table(("Workflow", "File"), rows, sources, code={"Workflow", "File"})


def options(root: Path, *, embed: bool) -> Table:
    # The embedding guide lists only the top-level build and feature switches.
    # The project build guide also covers the WGSL dependency.
    sources = ["CMakeLists.txt"]
    if not embed:
        sources.append("cmake/CaliperWgsl.cmake")
    rows = []
    for source in sources:
        for name, default in declarations(root / source, "option"):
            if not embed or name.startswith(("CALIPER_BUILD_", "CALIPER_WITH_")):
                rows.append((name, default))
    columns = ("Option", "Declared Default")
    return Table(columns, rows, sources, code=columns)


def cache_variables(root: Path) -> Table:
    # These files declare project cache entries. The guide excludes CMake and dependency settings.
    sources = ["CMakeLists.txt", "cmake/CaliperWgsl.cmake", "src/core/CMakeLists.txt"]
    rows = []
    for source in sources:
        for name, value in declarations(root / source, "set"):
            if name.startswith("CALIPER_"):
                rows.append((name, value or '""'))
    columns = ("Variable", "Initial Value")
    return Table(columns, rows, sources, code=columns)


def shader_paths(root: Path) -> Table:
    manifest = Path("src/gpu/shaders/manifest.json")
    programs = json.loads((root / manifest).read_text(encoding="utf-8"))["programs"]
    folders = dict.fromkeys((manifest.parent / file).parent for program in programs for file in program["sources"])
    # The committed program index identifies the output folder.
    index, = (root / manifest.parent).glob("*/programs.json")
    output = index.relative_to(root)
    rows = [(folder.as_posix() + "/",) for folder in folders]
    rows.extend([(manifest.as_posix(),), (output.parent.as_posix() + "/",)])
    return Table(("Path",), rows, [manifest, output], code={"Path"})


def read(name: str, root: Path) -> Table:
    if name == "presets":
        return presets(root)
    if name == "workflows":
        return workflows(root)
    if name == "shader paths":
        return shader_paths(root)
    if name == "application bundles":
        source = packages.WEB_PACKAGE_REL
        package = json.loads((root / source).read_text(encoding="utf-8"))
        columns = ("Bundle Stem", "Source")
        return Table(columns, list(package["appEntryPoints"].items()), [source], code=columns)
    if name in ("options", "embed options"):
        return options(root, embed=name == "embed options")
    if name == "cache":
        return cache_variables(root)
    if name == "services":
        hook = check_api_reference.load_hook(root)
        headers = sorted((root / check_api_reference.SERVICES).glob("*.h"))
        rows = []
        for path in headers:
            header = hook.parse_header(str(path))
            service, = (json.loads(item.value) for item in header.of("macro")
                        if item.value.startswith('"caliper.'))
            rows.append((service,))
        return Table(("Service",), rows, [path.relative_to(root) for path in headers], code={"Service"})
    if name == "extras":
        with (root / packages.PYPROJECT_REL).open("rb") as source:
            extras = tomllib.load(source)["project"]["optional-dependencies"]
        return Table(("Extra",), [(f"[{key}]",) for key in extras], [packages.PYPROJECT_REL], code={"Extra"})
    if name == "tasks":
        source = "src/agent/sidecar/conformance/tasks.json"
        tasks = json.loads((root / source).read_text(encoding="utf-8"))["tasks"]
        return Table(("#", "Request"), [(str(task["id"]), task["request"]) for task in tasks], [source])
    raise ValueError(f"unknown build table {name!r}")
