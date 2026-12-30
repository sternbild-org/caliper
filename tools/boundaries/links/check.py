"""Check native links with scan(build) and declare targets outside the layers in OUTSIDE."""

import json
import re
from collections import deque
from pathlib import Path

# These targets have no compiled layer source. Keep their edges because a
# library in a layer can use another layer through one of these targets.
OUTSIDE = {
    "caliper_blueprint_page": "Generated browser page",
    "caliper_new_template": "Generated instrument template",
    "caliper_embed": "Generated entry point for the shared embed library",
    "caliper_cpp": "Caliper C++ sender",
    "caliper_cpp_posix": "Archive of the live client objects for Caliper C++",
    "caliper_producer_shared": "Shared producer for Caliper C++",
    "caliper_cpp_controls_tests": "Caliper C++ control tests",
    "caliper_cpp_embed_tests": "Caliper C++ embed tests",
    "caliper_cpp_producer_tests": "Caliper C++ producer tests",
    "caliper_cpp_sending_tests": "Caliper C++ sender tests without the POSIX fixtures",
    "caliper_cpp_wire_tests": "Caliper C++ wire tests",
    "caliper_python_native_tests": "Native tests of Caliper Py",
    "embed_host": "Embed host example",
    "embed_version_tests": "Version tests of the canvas example",
    "hello_world": "First instrument example",
    "host_metrics": "Host metrics example",
    "my_embedder": "Offscreen canvas example",
    "my_instrument": "Instrument example",
    "my_instrument_tests": "Tests of the instrument example",
    "my_trainer": "Tensor views example",
    "my_viewer": "Offscreen image example",
    # CMake can omit source-free interfaces from the codemodel. The graph
    # still identifies each interface by its real name, including aliases.
    "caliper_builder_duckdb": "DuckDB link interface",
    "caliper_cpp_embed": "Caliper C++ embed headers",
    "caliper_sdk": "Caliper SDK headers",
    "caliper_sdk_testing": "Caliper SDK test headers",
    "caliper_ui_stack": "UI stack interface",
    "Luau.VM.Internals": "Luau internal headers",
    "Vulkan-Headers": "Vulkan headers",
    "doctest": "Test framework headers",
    "imterm": "Terminal headers",
    "nlohmann_json": "JSON headers",
    "osthreads": "Luau thread interface",
    "sternbild_tokens": "Theme constants",
    "tomlplusplus_tomlplusplus": "TOML headers",
    "volk_headers": "Vulkan loader headers",
}


def scan(build):
    """Yield one diagnostic per unplaced target or link to a later layer."""
    reply = build / ".cmake/api/v1/reply"

    def read(name):
        return json.loads((reply / name).read_text(encoding="utf-8"))

    try:
        index = max(reply.glob("index-*.json"), default=None)
        if index is None:
            raise ValueError("Missing CMake File API reply")
        entries = read(index.name)["reply"]
        cache = read(entries["cache-v2"]["jsonFile"])
        order = _layer_order(cache)
        model = read(entries["codemodel-v2"]["jsonFile"])
        if not model["configurations"]:
            raise ValueError("Empty CMake codemodel")
        for config in model["configurations"]:
            links = _read_graph(build / "links.dot")
            targets = {ref["id"]: read(ref["jsonFile"]) for ref in config["targets"]}
            layers = {t["name"]: _place(t, order) for t in targets.values() if t["type"] != "UTILITY"}
            if not layers:
                raise ValueError("No targets in the CMake codemodel")
            missing = layers.keys() - links.keys()
            if missing:
                raise ValueError("Missing targets in links.dot: " + ", ".join(sorted(missing)))
            _adjust_links(links, targets)
            yield from _violations(links, layers, order)
    except (OSError, ValueError, KeyError, IndexError, TypeError) as error:
        yield build, f"Cannot read CMake link data: {error}"


def _layer_order(cache):
    for entry in cache["entries"]:
        if entry["name"] == "CALIPER_TOP_LAYER":
            for prop in entry["properties"]:
                if prop["name"] == "STRINGS" and prop["value"]:
                    return prop["value"].split(";")
    raise ValueError("Missing or empty CALIPER_TOP_LAYER order")


def _read_graph(file):
    """Read CMake's numbered DOT nodes and edges, excluding the legend."""
    dot = file.read_text(encoding="utf-8")
    # Aliases follow the target name on separate lines of the same label.
    nodes = re.findall(r'"(node\d+)"\s*\[\s*label\s*=\s*"([^"]+)"', dot)
    names = {node: label.split(r"\n")[0] for node, label in nodes}
    links = {name: set() for name in names.values()}
    for source, dest in re.findall(r'"(node\d+)"\s*->\s*"(node\d+)"', dot):
        links[names[source]].add(names[dest])
    if not any(links.values()):
        raise ValueError(f"No target links in {file}")
    return links


def _place(target, order):
    paths = [Path(item["path"]).parts for item in target.get("sources", [])
             if "compileGroupIndex" in item]
    sources = [p for p in paths if p[0] == "src" and p[1] in order]
    # A root test can compile product sources. A module test keeps its
    # layer even when the same program also compiles shared test fixtures.
    if (target["type"] == "EXECUTABLE" and not any("tests" in p for p in sources)
            and any(p[0] == "tests" and p[1] != "support" for p in paths)):
        return "tests"
    if sources:
        return max((p[1] for p in sources), key=order.index)
    if any(p[0] == "tests" for p in paths):
        return "tests"
    # FetchContent, submodules and the wrappers build third-party code.
    folder = Path(target["paths"]["source"])
    if ("_deps" in folder.parts or folder.parts[:1] == ("third_party",)
            or folder.parts[:2] == ("cmake", "wrappers")
            or paths and all(p[0] == "third_party" for p in paths)):
        return "third_party"
    return None


def _adjust_links(links, targets):
    # CMake rearranges dependencies in a static cycle and adds transitive
    # pairs. Use only the evidence for build order and source objects here.
    for target in targets.values():
        if target["type"] == "UTILITY":
            continue
        graph = target["backtraceGraph"]
        for dep in target.get("dependencies", []):
            other = targets[dep["id"]]
            if "backtrace" in dep:
                node = graph["nodes"][dep["backtrace"]]
                if "command" in node and graph["commands"][node["command"]] == "add_dependencies":
                    links[target["name"]].discard(other["name"])
            elif other["type"] == "OBJECT_LIBRARY":
                links[target["name"]].add(other["name"])


def _violations(links, layers, order):
    for start in sorted(links):
        source = layers.get(start)
        if source is None and not OUTSIDE.get(start):
            yield start, "No layer or declared reason outside the layers"
        if source not in order:
            continue
        # Stop at the next layer. Its own links get a separate check.
        pending = deque([(start,)])
        seen = {start}
        while pending:
            route = pending.popleft()
            for name in sorted(links[route[-1]] - seen):
                seen.add(name)
                dest = layers.get(name)
                if dest not in order:
                    pending.append((*route, name))
                elif order.index(dest) > order.index(source):
                    path = " -> ".join([*route[1:], f"{name} ({dest})"])
                    yield start, f"({source}) -> {path}"
