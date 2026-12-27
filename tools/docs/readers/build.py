"""Read build declarations for the documentation without running a configure.

Each read owns its data. Invalid declarations raise ValueError.
"""

import ast
import json
import re
import tomllib
from pathlib import Path
from urllib.parse import urlsplit

import yaml

from tools.docs import check_api_reference
from tools.docs import generate_packages_reference as packages
from tools.docs.readers import Table
from tools.registry import registry


def calls(path: Path, command: str):
    """Read literal CMake declarations. A quoted argument can contain parentheses."""
    source = packages._strip_cmake_comments(path.read_text(encoding="utf-8"))
    pattern = rf'^\s*(?:{command})\s*\(((?:"(?:\\.|[^"\\])*"|[^()"])*)\)'
    for body in re.findall(pattern, source, re.M | re.I):
        yield [quoted or plain for quoted, plain in packages.TOKEN_RE.findall(body)]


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


def toolchains(root: Path) -> Table:
    cmake = "CMakeLists.txt"
    web = ".github/workflows/web.yml"
    (_, minimum), = calls(root / cmake, "cmake_minimum_required")
    with (root / packages.PYPROJECT_REL).open("rb") as source:
        python = tomllib.load(source)["project"]["requires-python"]
    workflow = yaml.load((root / web).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
    node, = (step["with"]["node-version"] for step in workflow["jobs"]["views"]["steps"]
             if step.get("uses", "").startswith("actions/setup-node@"))
    emscripten, errors = packages.parse_emscripten_version(root)
    if errors:
        raise ValueError("\n".join(errors))
    with (root / packages.VERSIONS_REL).open("rb") as source:
        torch = tomllib.load(source)["entries"]["libtorch"]
    rows = [("CMake", minimum.split("...")[0]), ("Python", python),
            ("Node.js", node), ("Emscripten", emscripten), (torch["title"], torch["value"])]
    return Table(("Tool or Runtime", "Minimum or Pin"), rows,
                 [cmake, packages.PYPROJECT_REL, web, packages.EMSCRIPTEN_VERSION_REL, packages.VERSIONS_REL],
                 code={"Minimum or Pin"})


def target_properties(root: Path, sources, key: str):
    for source in sources:
        for args in calls(root / source, "set_target_properties"):
            start = args.index("PROPERTIES")
            properties = dict(zip(args[start + 1::2], args[start + 2::2], strict=True))
            if key in properties:
                for target in args[:start]:
                    yield target, properties[key]


def exports(root: Path, cmake: str, component: str, properties: str):
    installs = [args for args in calls(root / cmake, "install")
                if ("COMPONENT", component) in zip(args, args[1:])]
    names = dict(target_properties(root, [properties], "EXPORT_NAME"))
    for kind, *args in installs:
        if kind == "TARGETS" and "EXPORT" in args:
            index = args.index("EXPORT")
            namespace, = (rule[3] for rule in installs if rule[:3] == ["EXPORT", args[index + 1], "NAMESPACE"])
            for target in args[:index]:
                yield target, namespace + names.get(target, target)


def sdk_libraries(root: Path, cmake: str, stack: str):
    yield from exports(root, cmake, "sdk", cmake)
    # The installed package builds the UI stack from source and adds its alias.
    for name, kind, *args in calls(root / stack, "add_library"):
        if kind == "ALIAS":
            yield args[0], name


def sdk_targets(root: Path) -> Table:
    cmake = "CMakeLists.txt"
    stack = "sdk/instrument/cmake/caliper-ui-stack.cmake"
    rows = [(name,) for _, name in sdk_libraries(root, cmake, stack)]
    return Table(("Target",), rows, [cmake, stack], code={"Target"})


def deployment_target(root: Path, source: str) -> tuple[str, str]:
    values = {key: value for key, value, *_ in calls(root / source, "set")}
    name = "CMAKE_OSX_DEPLOYMENT_TARGET"
    return name, packages._expand_cmake_vars(values[name], values)


def sdk_variables(root: Path) -> Table:
    template = "sdk/instrument/cmake/caliper-sdk-info.cmake.in"
    minimum = "cmake/CaliperMacOSTarget.cmake"
    with (root / packages.VERSIONS_REL).open("rb") as source:
        versions = tomllib.load(source)["entries"]
    _, macos = deployment_target(root, minimum)
    rows = []
    for name, variable, *_ in calls(root / template, "set"):
        if not variable.startswith("@"):
            continue
        if variable == "@CALIPER_SDK_VERSION@":
            value = versions["sdk_version"]["value"]
        elif variable == "@CALIPER_SDK_ABI_EPOCH@":
            value = str(versions["abi_epoch"]["value"])
        elif variable == "@CMAKE_OSX_DEPLOYMENT_TARGET@":
            value = macos
        else:
            # These values belong to the build that installs the package.
            value = variable
        rows.append((name, value))
    return Table(("Variable", "Version or Input"), rows, [template, packages.VERSIONS_REL, minimum],
                 code={"Variable", "Version or Input"})


def abi_toolchains(root: Path) -> Table:
    minimum = "cmake/CaliperMacOSTarget.cmake"
    cmake = "CMakeLists.txt"
    crt, = ((name, default) for name, _, default in calls(root / cmake, "option")
            if name == "CALIPER_STATIC_CRT")
    columns = ("CMake Setting", "Default")
    return Table(columns, [deployment_target(root, minimum), crt], [minimum, cmake], code=columns)


def install_rules(source: Path, component: str):
    """Each artifact group of install(TARGETS) has its own component and options."""
    for kind, *args in calls(source, "install"):
        destinations = [i for i, arg in enumerate(args) if arg == "DESTINATION"]
        for index, end in zip(destinations, destinations[1:] + [len(args)]):
            options = args[index + 2:end]
            if "COMPONENT" not in options or options[options.index("COMPONENT") + 1] != component:
                continue
            rule = args[index - 1] if kind == "TARGETS" else kind
            if "OPTIONAL" in options:
                rule += " OPTIONAL"
            yield args[index + 1] + "/", rule, args[:index]


def ui_destination(source: Path) -> str:
    base, = (value for name, value, *_ in calls(source, "set") if name == "_ui_dest")
    return base + "/"


def destinations(root: Path, component: str) -> Table:
    cmake = "CMakeLists.txt" if component == "sdk" else "cmake/CaliperEmbed.cmake"
    sources = [cmake]
    paths = dict.fromkeys(path for path, _, _ in install_rules(root / cmake, component))
    if component == "sdk":
        stack = "cmake/CaliperUiStack.cmake"
        sources.append(stack)
        paths[ui_destination(root / stack)] = None
    return Table(("Destination",), [(path,) for path in paths], sources, code={"Destination"})


def installation(root: Path, component: str) -> Table:
    cmake = "cmake/CaliperEmbed.cmake"
    sources = [cmake]
    if component == "cpp":
        cmake = "cmake/CaliperPackage.cmake"
        sources.extend(["sdk/cpp/CMakeLists.txt", "sdk/cpp/producer_and_tests.cmake", cmake])
    outputs = dict(target_properties(root, sources, "OUTPUT_NAME"))
    rows = []
    for destination, rule, inputs in install_rules(root / cmake, component):
        if rule == "FILES":
            name = ", ".join(Path(item).name for item in inputs)
        elif rule == "DIRECTORY":
            name, = inputs
            name = name.removeprefix("${CMAKE_SOURCE_DIR}/")
        elif rule == "EXPORT":
            name = inputs[inputs.index("FILE") + 1] if "FILE" in inputs else inputs[0] + ".cmake"
        else:
            name = outputs[inputs[0]]
        rows.append((destination, rule, name))
    columns = ("Destination", "Install Rule", "Output Name or Files")
    return Table(columns, rows, sources, code=columns)


def sdk_headers(source: Path) -> tuple[str, str]:
    include, = (arg.removeprefix("$<INSTALL_INTERFACE:").removesuffix(">")
                for target, *args in calls(source, "target_include_directories")
                if target == "caliper_sdk" for arg in args if arg.startswith("$<INSTALL_INTERFACE:"))
    folder, = (files[0] for path, kind, files in install_rules(source, "sdk")
               if kind == "DIRECTORY" and path == include + "/")
    return folder, include + "/"


def package_targets(root: Path) -> Table:
    package = "cmake/CaliperPackage.cmake"
    cpp = "sdk/cpp/CMakeLists.txt"
    config = "cmake/CaliperConfig.cmake.in"
    embed = "cmake/CaliperEmbed.cmake"
    sdk = "CMakeLists.txt"
    sources = [package, cpp, config, embed, sdk]
    (_, sender), = exports(root, package, "cpp", cpp)
    (_, view), = exports(root, embed, "embed", embed)
    instrument = dict(exports(root, sdk, "sdk", sdk))["caliper_sdk"]
    wrapper, = (name for name, *args in calls(root / config, "add_library")
                if args == ["INTERFACE", "IMPORTED"])
    header, = (Path(value).name for key, value, *_ in calls(root / config, "set")
               if key == "_caliper_embed_header")
    # The public C++ headers sit directly under caliper/. The detail headers
    # implement those interfaces and are not entry points for consumers.
    public = [Path(item).name for path, kind, files in install_rules(root / package, "cpp")
              if kind == "FILES" and path.endswith("/caliper/") for item in files if item.endswith(".hpp")]
    public.remove(header)
    api, = (items for key, *items in calls(root / embed, "foreach") if key == "_header")
    include, _ = sdk_headers(root / sdk)
    headers = sorted((root / include / "caliper").glob("*.h"))
    sources.extend(path.relative_to(root) for path in headers)
    rows = [(sender, ", ".join(public)), (wrapper, header), (view, ", ".join(api)),
            (instrument, ", ".join(path.name for path in headers))]
    columns = ("CMake Target", "Public Headers")
    return Table(columns, rows, sources, code=columns)


def instrument_inputs(root: Path) -> Table:
    cmake = "CMakeLists.txt"
    alias = "sdk/instrument/cmake/caliper-ui-stack.cmake"
    helper = "sdk/instrument/cmake/CaliperAddInstrument.cmake"
    stack = "cmake/CaliperUiStack.cmake"
    libraries = dict(sdk_libraries(root, cmake, alias))
    # The SDK helper links the installed, namespaced dependencies privately to each instrument.
    links, = (items for target, scope, *items in calls(root / helper, "target_link_libraries")
              if target == "${target}" and scope == "PRIVATE" and any("::" in item for item in items))
    _, include = sdk_headers(root / cmake)
    directories = {libraries["caliper_sdk"]: include,
                   libraries["caliper_sdk_ui_stack"]: ui_destination(root / stack)}
    rows = [(directories[link], link) for link in links]
    columns = ("Installed Source", "Link Target")
    return Table(columns, rows, [helper, cmake, alias, stack], code=columns)


def renderer_selection(root: Path) -> Table:
    native = ["CMakeLists.txt", "src/runtime/renderer/CMakeLists.txt"]
    web = Path("web/wasm/CMakeLists.txt")
    # Native builds link platform backends into libcaliper. WebAssembly declares its renderer in the view layer.
    platforms = {}
    for source in native:
        links = {item for name, *items in calls(root / source, "target_link_libraries")
                 if name == "libcaliper" for item in items}
        for name, _, *files in calls(root / source, "add_library"):
            if name in links and name.endswith("_backend"):
                backend = name.removeprefix("caliper_").removesuffix("_backend")
                renderer, = (Path(file).name for file in files if Path(file).parent.name == "platform")
                platforms.setdefault(backend, []).append(renderer)
    layer, = (files for name, _, *files in calls(root / web, "add_library") if name == "caliper_view_layer")
    browser, = (Path(file) for file in layer if file.endswith("_renderer.cpp"))
    platforms[browser.stem.removesuffix("_renderer")] = [browser.name]
    rows = [(backend.title().replace("gpu", "GPU"), ", ".join(labels)) for backend, labels in platforms.items()]
    return Table(("Backend", "Renderer Sources"), rows, [*native, web], code={"Renderer Sources"})


def options(root: Path, *, embed: bool) -> Table:
    sources = ["CMakeLists.txt"]
    if not embed:
        sources.append("cmake/CaliperWgsl.cmake")
    defaults = {}
    for source in sources:
        for name, _, default in calls(root / source, "option"):
            if embed and not name.startswith(("CALIPER_BUILD_", "CALIPER_WITH_")):
                continue
            # An option can have different declarations in platform branches.
            # Report their arguments without evaluating the conditions.
            defaults.setdefault(name, {})[default] = None
    rows = [(name, ", ".join(values)) for name, values in defaults.items()]
    columns = ("Option", "Declared Default")
    return Table(columns, rows, sources, code=columns)


def cache_variables(root: Path) -> Table:
    sources = ["CMakeLists.txt", "cmake/CaliperWgsl.cmake", packages.CMAKE_DEPS_REL,
               "src/core/CMakeLists.txt", "tests/CMakeLists.txt"]
    rows = []
    for source in sources:
        for args in calls(root / source, "set"):
            # FORCE assigns a new value after detection, not the initial value.
            if args[2:3] == ["CACHE"] and args[0].startswith("CALIPER_") and "FORCE" not in args:
                rows.append((args[0], args[1] or '""'))
    columns = ("Variable", "Initial Value")
    return Table(columns, rows, sources, code=columns)


def modules(root: Path) -> Table:
    core = Path("src/core/CMakeLists.txt")
    agent = Path("src/agent/CMakeLists.txt")
    sources = [core, agent]
    # The standalone builder declares its sandbox with a source directory.
    # The other two directories each declare a literal list of module names.
    sandbox, = (directory for directory, *_ in calls(root / core, "add_subdirectory")
                if directory.startswith("${_caliper_repo_root}/src/"))
    folders = [Path(sandbox.removeprefix("${_caliper_repo_root}/"))]
    for source in (core, agent):
        names, = (items for key, *items in calls(root / source, "foreach") if key == "module")
        folders.extend(source.parent / name for name in names)
    rows = []
    for folder in folders:
        source = folder / "CMakeLists.txt"
        sources.append(source)
        targets = [args[0] for args in calls(root / source, "add_library|add_executable")]
        if not targets or any("$" in target for target in targets):
            raise ValueError(f"{source}: expected literal target names")
        rows.append((folder.as_posix() + "/", ", ".join(targets)))
    return Table(("Module", "Targets"), rows, sources, code={"Module", "Targets"})


def registrations(source: Path):
    for args in calls(source, "add_test"):
        if args[:1] == ["NAME"] and args[2:3] == ["COMMAND"]:
            yield args[1], args[3], args[4:]


def suite_reference(root: Path) -> Table:
    cmake = "CMakePresets.json"
    agent = Path("src/agent/sidecar/CMakeLists.txt")
    tests = "tests/CMakeLists.txt"
    pieces = Path("tests/interface/interp_pieces/CMakeLists.txt")
    npm = "package.json"
    gpu = "src/gpu/CMakeLists.txt"
    sources = [cmake, agent, tests, pieces, npm, gpu]
    config = json.loads((root / cmake).read_text(encoding="utf-8"))
    release, = (entry for entry in config["testPresets"] if entry.get("configurePreset") == "release")
    build, = (row[2] for row in presets(root).rows if row[0] == release["configurePreset"])
    rows = [(build + "/", "ctest --preset " + release["name"])]
    ctest = "ctest --test-dir " + build

    for name, _, args in registrations(root / agent):
        if "pytest" in args:
            path, = (arg for arg in args if arg.startswith("${CMAKE_CURRENT_SOURCE_DIR}/"))
            folder = agent.parent / path.removeprefix("${CMAKE_CURRENT_SOURCE_DIR}/")
            rows.append((folder.as_posix() + "/", f"{ctest} -R '^{name}$'"))

    # The hidden app entries share a label and a suffix. Each uses a different script.
    cases, = (items for key, *items in calls(root / tests, "foreach") if key == "_app_test")
    template, = (name for name, _, _ in registrations(root / tests) if "${_app_test}" in name)
    script, = (arg for name, _, args in registrations(root / tests) if name == template
               for arg in args if arg.endswith(".py"))
    label, = (args[args.index("LABELS") + 1] for name, *args in calls(root / tests, "set_tests_properties")
              if name == template and "LABELS" in args)
    files = [script.removeprefix("${CMAKE_SOURCE_DIR}/").replace("${_app_test}", case) for case in cases]
    suffix = template.split("${_app_test}")[1]
    rows.append((", ".join(files), f"{ctest} -L {label} -R '{suffix}$'"))

    labels = [set(args[args.index("LABELS") + 1].split(";"))
              for args in calls(root / pieces, "set_tests_properties") if "LABELS" in args]
    if "interp" not in set.intersection(*labels):
        raise ValueError(f"{pieces}: no common interp label")
    rows.append((pieces.parent.as_posix() + "/", f"{ctest} -L interp"))

    for workspace in json.loads((root / npm).read_text(encoding="utf-8"))["workspaces"]:
        package = Path(workspace) / "package.json"
        browser = package.with_name("playwright.config.ts")
        sources.extend([package, browser])
        scripts = json.loads((root / package).read_text(encoding="utf-8"))["scripts"]
        commands = [f"npm {key} -w {workspace}" if key == "test" else f"npm run {key} -w {workspace}"
                    for key in scripts if key == "test" or key.startswith("test:")]
        folder, = re.findall(r"testDir:\s*['\"]([^'\"]+)['\"]", (root / browser).read_text(encoding="utf-8"))
        rows.append((f"{workspace}/{folder}/", " && ".join(commands)))

    variables = {args[0]: args[1] for args in calls(root / gpu, "set") if len(args) >= 2}
    for name, _, args in registrations(root / gpu):
        for arg in args:
            if arg.endswith(".py"):
                file = packages._expand_cmake_vars(arg, variables).removeprefix("${CMAKE_SOURCE_DIR}/")
                rows.append((Path(file).parent.as_posix() + "/", f"{ctest} -R '^{name}$'"))
    columns = ("Location", "Command")
    return Table(columns, rows, sources, code=columns)


def builder_tests(root: Path) -> Table:
    cmake = "CMakeLists.txt"
    modules = "cmake/CaliperModuleTests.cmake"
    sources = [cmake, modules]
    template, = (value for key, value in calls(root / modules, "set") if key == "target")
    groups = {}
    for name, command, args in registrations(root / cmake):
        if not command.startswith("caliper_app_") or not any(arg.startswith("--test-case") for arg in args):
            continue
        if "${_name}" in name:
            # The page lists each declared name once across platforms. The filters can differ.
            cases, = (items for key, *items in calls(root / cmake, "set") if key == "_app_live_cases")
            for args in calls(root / cmake, "list"):
                if args[:2] == ["APPEND", "_app_live_cases"]:
                    cases.extend(args[2:])
            filters = dict(case.split("|", 1) for case in cases)
            for key in filters:
                groups.setdefault(key.split("_")[0], []).append(name.replace("${_name}", key))
        else:
            groups.setdefault(name.removesuffix("_hidden"), []).append(name)

    rows = [(", ".join(names),) for names in groups.values()]
    for source, *_ in calls(root / cmake, "include"):
        if not source.startswith("src/app/builder/"):
            continue
        sources.append(source)
        # Include app suites and the headless and GPU splits of the same fixture.
        tests = list(registrations(root / source))
        split = {command for _, command, args in tests if any(arg.startswith("--test-suite-exclude=") for arg in args)}
        names = [template.replace("${module}", module) for module, *_ in calls(root / source, "caliper_module_tests")]
        names.extend(name for name, command, args in tests if command in split or "--test-suite=app" in args)
        if names:
            rows.append((", ".join(names),))
    return Table(("Entry",), rows, sources, code={"Entry"})


def graphics_tests(root: Path) -> Table:
    programs = "src/compute/programs/CMakeLists.txt"
    core = "src/core/CMakeLists.txt"
    sources = [programs, core]
    builder = [name for name, _, _ in registrations(root / programs)]
    template, = (name for name, _, _ in registrations(root / core) if "${module}" in name)
    for directory in ("src/core/blueprint", "src/core/commands", "src/core/session", "src/agent/mcp"):
        source = Path(directory) / "CMakeLists.txt"
        sources.append(source)
        module, = (key for key, *_ in calls(root / source, "caliper_builder_add_tests") if key == source.parent.name)
        builder.append(template.replace("${module}", module))

    def fixture(source, file):
        sources.append(source)
        target, = (name for name, *files in calls(root / source, "add_executable")
                   if any(Path(item).name == file for item in files))
        return [name for name, command, _ in registrations(root / source) if command == target]

    builder.extend(fixture("tests/runtime.cmake", "test_piece_commands.cpp"))
    rows = [(", ".join(builder),)]
    for source, file in (("CMakeLists.txt", "test_draw_runtime.cpp"),
                         ("tests/CMakeLists.txt", "gfx_main.cpp"),
                         ("src/compute/producer/CMakeLists.txt", "test_producer_derive.cpp"),
                         ("tests/interface/points_match/CMakeLists.txt", "test_points_match.mm")):
        rows.append((", ".join(fixture(source, file)),))

    host = "src/runtime/blueprint_runtime/CMakeLists.txt"
    sources.append(host)
    # The host runs the regular CPU and GPU cases apart from gallery and long cases.
    names = [name for name, _, args in registrations(root / host)
             if ("--test-suite=gpu" in args or any(arg.startswith("--test-suite-exclude=") for arg in args))
             and not any(arg.startswith("--source-file=") for arg in args)]
    rows.append((", ".join(names),))
    for script in sorted((root / "sdk/python/tests").glob("test_programs*pieces.py")):
        path = script.relative_to(root)
        sources.append(path)
        rows.append((path.as_posix(),))
    return Table(("Entry",), rows, sources, code={"Entry"})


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


def luau_pin(root: Path) -> Table:
    source = packages.CMAKE_DEPS_REL
    settings = {args[0]: args[1] for args in calls(root / source, "set") if len(args) >= 2}
    archive, = (args for name, *args in calls(root / source, "caliper_declare_archive") if name == "luau")
    url = packages._expand_cmake_vars(archive[archive.index("URL") + 1], settings)
    digest = packages._expand_cmake_vars(archive[archive.index("URL_HASH") + 1], settings)
    project = urlsplit(url).path.split("/archive/")[0].lstrip("/")
    tag = packages._extract_url_pin(url)
    if not tag or not digest.startswith("SHA256="):
        raise ValueError(f"{source}: expected a Luau archive tag and SHA-256")
    flags = [f"{key}={value}" for key, value in settings.items() if key.startswith("LUAU_")]
    rows = [("Upstream Project", project), ("Version and Git Tag", tag),
            ("Tarball SHA-256", digest.removeprefix("SHA256=")), ("Build Flags", ", ".join(flags))]
    return Table(("Property", "Pinned Value"), rows, [source], code={"Pinned Value"})


def web_bundles(root: Path) -> Table:
    js = Path("sdk/js/build.mjs")
    package = "tools/package/build_web.py"
    replay = "docs-theme/hooks/replay_assets.py"
    wasm = "tools/package/wasm_views.py"

    def literal(source, name):
        tree = ast.parse((root / source).read_text(encoding="utf-8"), filename=source)
        value, = (node.value for node in tree.body if isinstance(node, ast.Assign)
                  for target in node.targets if isinstance(target, ast.Name) and target.id == name)
        return ast.literal_eval(value)

    # The esbuild entry point map is a literal object of quoted string pairs.
    mapping, = re.findall(r"^\s*entryPoints:\s*(\{[^{}]*\})", (root / js).read_text(encoding="utf-8"), re.M)
    entries = ast.literal_eval(mapping)
    files = [file for file in literal(package, "REQUIRED") if file.endswith(".js")]
    files.extend(file for file, _ in literal(replay, "STATIC_ASSETS") if file.endswith(".js"))
    rows = [(file, (js.parent / entries[Path(file).stem]).as_posix()) for file in files]
    folder, = (path for path in literal(wasm, "INPUTS") if path.startswith("web/"))
    rows.append((", ".join(literal(wasm, "FILES")), folder + "/"))
    columns = ("File", "Source")
    return Table(columns, rows, [js, package, replay, wasm], code=columns)


def python_extensions(root: Path) -> Table:
    native = Path("src/runtime/embed/python.cmake")
    python = Path("sdk/python/CMakeLists.txt")
    netio = python.parent / "netio/module.cmake"
    with (root / packages.PYPROJECT_REL).open("rb") as source:
        wheel = tomllib.load(source)["tool"]["scikit-build"]
    # The wheel declares one package. Its build targets select which native extensions ship with it.
    package, = wheel["wheel"]["packages"]
    variables = {"CMAKE_CURRENT_LIST_DIR": netio.parent.as_posix()}
    for name, value in calls(root / netio, "set"):
        variables[name] = packages._expand_cmake_vars(value, variables)
    modules = {}
    for source in (native, python, netio):
        for name, _, file in calls(root / source, "nanobind_add_module"):
            path = Path(packages._expand_cmake_vars(file, variables))
            if source == python:
                path = python.parent / path
            relative = (root / path).resolve().relative_to(root.resolve())
            modules.setdefault(name, []).append(relative.as_posix())
    rows = [(Path(package).name + "." + target, ", ".join(modules[target]))
            for target in wheel["build"]["targets"] if target in modules]
    columns = ("Module", "Source File")
    return Table(columns, rows, [packages.PYPROJECT_REL, native, python, netio], code=columns)


def process_entries(root: Path) -> Table:
    cmake = "CMakeLists.txt"
    host = "src/runtime/instrument_process/services.cmake"
    mcp = "src/agent/mcp/CMakeLists.txt"
    app, = (name for name, *files in calls(root / cmake, "add_executable") if "src/app/main.cpp" in files)
    rows = [(app,)]
    for source in (host, mcp):
        rows.extend((name,) for name, *_ in calls(root / source, "add_executable"))
    with (root / packages.PYPROJECT_REL).open("rb") as source:
        scripts = tomllib.load(source)["project"]["scripts"]
    rows.extend((name,) for name, entry in scripts.items() if entry.startswith("caliper.agent."))
    return Table(("Process",), rows, [cmake, host, mcp, packages.PYPROJECT_REL], code={"Process"})


def write_command(root: Path, program: str) -> tuple[str, ast.Module]:
    source = (root / program).read_text(encoding="utf-8")
    tree = ast.parse(source, filename=program)
    # Both generators declare a write mode through argparse.
    flag, = (node.args[0].value for node in ast.walk(tree)
             if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
             and node.func.attr == "add_argument" and node.args
             and isinstance(node.args[0], ast.Constant) and node.args[0].value == "--write")
    # The command column follows the interpreter and write option declared by the script.
    interpreter = source.splitlines()[0].removeprefix("#!").split()[-1]
    return f"{interpreter} {program} {flag}", tree


def generators(root: Path) -> Table:
    program = "tools/registry/registry.py"
    piece = "tools/docs/generate_piece_reference.py"
    sources = [program, piece]
    rows = []
    command, _ = write_command(root, program)
    for name in registry.resolve_registries(root):
        handler = registry.HANDLERS[name]
        for target in handler.full_targets:
            if target.rel.endswith(".md"):
                source = f"{registry.REGISTRY_DIR_REL}/{handler.name}.toml"
                sources.append(source)
                rows.append((command, target.rel, source))

    # The generator declares paths for the two pages together. Its individual
    # renderers choose which inputs they use, so keep one row for the command.
    paths = {}
    command, tree = write_command(root, piece)
    for node in tree.body:
        if isinstance(node, ast.Assign):
            for target in node.targets:
                if isinstance(target, ast.Name) and target.id.endswith("_REL"):
                    paths[target.id] = ast.literal_eval(node.value)
    outputs = paths.pop("OUTPUT_REL"), paths.pop("CALL_CARD_REL")
    rows.append((command, ", ".join(outputs), ", ".join(paths.values())))
    columns = ("Command", "Generated File", "Canonical Source")
    return Table(columns, rows, sources, code=columns)


def read(name: str, root: Path) -> Table:
    if name == "presets":
        return presets(root)
    if name == "workflows":
        return workflows(root)
    if name == "toolchains":
        return toolchains(root)
    if name == "abi toolchains":
        return abi_toolchains(root)
    if name == "renderer build selection":
        return renderer_selection(root)
    if name == "suite reference":
        return suite_reference(root)
    if name == "builder test entries":
        return builder_tests(root)
    if name == "graphics test entries":
        return graphics_tests(root)
    if name == "shader paths":
        return shader_paths(root)
    if name == "luau pin":
        return luau_pin(root)
    if name == "process entry points":
        return process_entries(root)
    if name == "python extensions":
        return python_extensions(root)
    if name == "web bundles":
        return web_bundles(root)
    if name == "generators":
        return generators(root)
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
    if name == "sdk targets":
        return sdk_targets(root)
    if name == "cpp package targets":
        return package_targets(root)
    if name == "sdk variables":
        return sdk_variables(root)
    if name in ("sdk destinations", "embed destinations"):
        return destinations(root, name.split()[0])
    if name in ("cpp installation", "embed installation"):
        return installation(root, name.split()[0])
    if name == "instrument library inputs":
        return instrument_inputs(root)
    if name == "instrument arguments":
        source = "sdk/instrument/cmake/CaliperAddInstrument.cmake"
        groups, = (args[3:] for args in calls(root / source, "cmake_parse_arguments")
                   if args[:1] == ["PARSE_ARGV"])
        rows = [(key,) for group in groups for key in group.split(";") if key]
        return Table(("Argument",), rows, [source], code={"Argument"})
    if name == "modules":
        return modules(root)
    if name == "application":
        source = "CMakeLists.txt"
        files, = (args for target, *args in calls(root / source, "add_executable") if target == "caliper")
        folder = "src/app/application/"
        rows = [(path.removeprefix(folder),) for path in files if path.startswith(folder)]
        return Table(("Source File",), rows, [source], code={"Source File"})
    if name == "layers":
        source = "CMakeLists.txt"
        layers, = (values for key, *values in calls(root / source, "set") if key == "_layers")
        return Table(("Layer",), [(layer,) for layer in layers], [source], code={"Layer"})
    if name == "extras":
        with (root / packages.PYPROJECT_REL).open("rb") as source:
            extras = tomllib.load(source)["project"]["optional-dependencies"]
        return Table(("Extra",), [(f"[{key}]",) for key in extras], [packages.PYPROJECT_REL], code={"Extra"})
    if name == "conformance options":
        source = "tests/commands/conformance_main.cpp"
        text = (root / source).read_text(encoding="utf-8")
        # Read the adjacent string literals of the usage declaration only.
        usage, = re.findall(r'^const char\* kUsage\s*=((?:\s*"(?:[^"\\]|\\.)*")+);', text, re.M)
        flags = re.findall(r"--[\w-]+", usage)
        return Table(("Option",), [(flag,) for flag in flags], [source], code={"Option"})
    if name == "tasks":
        source = "src/agent/sidecar/conformance/tasks.json"
        tasks = json.loads((root / source).read_text(encoding="utf-8"))["tasks"]
        return Table(("#", "Request"), [(str(task["id"]), task["request"]) for task in tasks], [source])
    raise ValueError(f"unknown build table {name!r}")
