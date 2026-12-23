"""Use Import Linter contracts without importing the native Caliper Py extensions."""

from pathlib import Path
import sys

from importlinter import configuration
from importlinter.contracts.forbidden import ForbiddenContract
from importlinter.contracts.layers import LayersContract


def violations(graph):
    modules = graph.modules
    options = {"root_packages": ["caliper"]}
    agent = {"caliper.agent"} | graph.find_descendants("caliper.agent")
    interp = {"caliper.interp"} | graph.find_descendants("caliper.interp")
    # The parent package overlaps both children. Treat its initializer as
    # one module, or a child would be forbidden to import its own code.
    for target, sources, forbidden in [
        ("caliper.agent", modules - agent, agent),
        ("caliper.interp", {"caliper"}, interp),
    ]:
        contract = ForbiddenContract(target, options, {
            "source_modules": sorted(sources),
            "forbidden_modules": sorted(forbidden),
            "as_packages": "false",
            # A direct edge identifies the exact file to repair.
            "allow_indirect_imports": "true",
        })
        report = contract.check(graph, verbose=False)
        for dependency in report.metadata["invalid_chains"]:
            for chain in dependency["chains"]:
                yield chain[0]

    # The rest of the package is one layer. The colon permits imports
    # between its siblings. Import Linter includes each child's descendants.
    public = sorted(name for name in modules - agent - interp if name.count(".") == 1)
    contract = LayersContract("Caliper Py", options, {
        "layers": ["caliper.interp", " : ".join(public)],
    })
    report = contract.check(graph, verbose=False)
    for dependency in report.metadata["invalid_dependencies"]:
        for route in dependency["routes"]:
            yield route["chain"][-1]
            yield from route["extra_lasts"]


def scan(root):
    configuration.configure()
    package = Path("sdk/python")
    sys.path.insert(0, str((root / package).resolve()))
    # The import system answers from a loaded package before it reads the path.
    loaded = sys.modules.pop("caliper", None)
    try:
        # CI must see edits even when a previous run left a cache.
        graph = configuration.settings.GRAPH_BUILDER.build(["caliper"], cache_dir=None)
    finally:
        sys.path.pop(0)
        if loaded is not None:
            sys.modules["caliper"] = loaded
    for link in violations(graph):
        path = package.joinpath(*link["importer"].split("."))
        path = path / "__init__.py" if (root / path).is_dir() else path.with_suffix(".py")
        for line in link["line_numbers"]:
            yield path.as_posix(), link["imported"]
