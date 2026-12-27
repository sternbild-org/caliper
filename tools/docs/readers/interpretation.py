"""Read score expansions and graph inputs without importing Caliper Py.

Each call owns its parsed data and raises ValueError for inconsistent declarations.
"""

import ast
import tomllib
from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry, registry_commands

PROTOCOL = "sdk/python/caliper/_interpret_protocol.py"
PUBLISH = "sdk/python/caliper/_publish.py"
PIECES = "sdk/python/caliper/_programs_pieces.py"
GRAPH = "src/compute/programs/library/pieces/attribution_graph/1/piece.toml"


def declaration(root: Path, source: str, name: str) -> ast.expr:
    # The piece validator keeps its literal dtype table local to the function.
    try:
        module = ast.parse((root / source).read_text(encoding="utf-8"), filename=source)
    except SyntaxError as error:
        raise ValueError(f"{source}: {error}") from error
    values = [
        node.value for node in ast.walk(module) if isinstance(node, ast.Assign)
        and any(isinstance(target, ast.Name) and target.id == name for target in node.targets)
    ]
    if len(values) != 1:
        raise ValueError(f"{source}: expected one declaration of {name}")
    return values[0]


def frozen_names(node: ast.expr) -> frozenset[str]:
    match node:
        case ast.Call(func=ast.Name(id="frozenset"), args=[ast.Tuple() | ast.Set() | ast.List()], keywords=[]):
            names = ast.literal_eval(node.args[0])
            if all(isinstance(name, str) for name in names):
                return frozenset(names)
    raise ValueError(f"expected a literal frozenset of names at line {node.lineno}")


def expansion_rows(root: Path, expansions: dict) -> list[tuple[str, str, str]]:
    declared = declaration(root, PROTOCOL, "EVAL_EXPANSIONS")
    if not isinstance(declared, ast.Dict):
        raise ValueError(f"{PROTOCOL}: expected a dictionary of expansions")
    keys = {ast.literal_eval(key): frozen_names(value) for key, value in zip(declared.keys, declared.values)}
    if not expansions or keys.keys() != expansions.keys():
        raise ValueError(f"run.eval expansions {list(expansions)} differ from {PROTOCOL} {list(keys)}")

    rows = []
    for name, schema in expansions.items():
        fields = schema["properties"].keys()
        # A scores request must supply exactly the keys of its expansion.
        if fields != keys[name] or set(schema["required"]) != keys[name]:
            raise ValueError(f"run.eval {name} declares {list(fields)} and requires {schema['required']}, "
                             f"but {PROTOCOL} expects {sorted(keys[name])}")
        rows.append((name, ", ".join(fields), schema["description"]))
    return rows


def trace_sources(root: Path) -> Table:
    graph = tomllib.loads((root / GRAPH).read_text(encoding="utf-8"))
    published = frozen_names(declaration(root, PUBLISH, "INTERPRETATION_TENSORS"))
    names = ast.literal_eval(declaration(root, PIECES, "dtype_names"))
    if not isinstance(names, dict):
        raise ValueError(f"{PIECES}: expected a dictionary of dtype names")
    types = {dtype: name for name, dtype in names.items()}
    rows = []
    for slot in graph["inputs"]:
        # Graph bindings remove the graph_ prefix. The other trace tensors serve the logit bars.
        tensor = "trace." + slot["name"].removeprefix("graph_")
        if tensor not in published:
            raise ValueError(f"{GRAPH}: {tensor} is absent from {PUBLISH}")
        dtype = slot["dtype"]
        if dtype not in types:
            raise ValueError(f"{GRAPH}: {tensor} requires {dtype}, which is absent from {PIECES}")
        rows.append((f"live:{tensor}", types[dtype]))
    return Table(("Source", "Type"), rows, (GRAPH, PUBLISH, PIECES), code={"Source", "Type"})


def read(name: str, root: Path) -> Table:
    if name == "scores reply":
        commands = registry_commands.build(registry.load_registry(root, "commands"))
        for command in commands:
            if command.name == "run.eval":
                expansions = command.args["properties"]["expand"]["properties"]
                sources = (registry_commands.SOURCE_REL, "registry/events.toml", "registry/versions.toml",
                           "registry/codes.toml", PROTOCOL)
                return Table(("Expansion", "Keys", "Batch Rows"), expansion_rows(root, expansions),
                             sources, code={"Expansion", "Keys"})
        raise ValueError(f"{registry_commands.SOURCE_REL}: missing run.eval")
    if name == "trace-sources":
        return trace_sources(root)
    raise ValueError(f"unknown interpretation table {name!r}")
