"""Build the Caliper CLI tables from the same invocations as the executable."""

import tomllib
from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry_cli as cli
from tools.registry.registry_markdown import md_code


def read(name: str, root: Path) -> Table:
    sources = [cli.CLI_TOML_REL]
    with (root / cli.CLI_TOML_REL).open("rb") as source:
        data = tomllib.load(source)
    cli.validate_cli(data)
    options, entries = data["options"], data["entries"]
    if name == "usage":
        rows = [(cli.invocation(options, entry),) for entry in entries.values()]
        return Table(("Usage",), rows, sources, code={"Usage"})
    kind, _, command = name.partition(" ")
    if kind == "options":
        # The help text groups the children of an option with it. The table gives each one a row.
        flags = [flag for part in entries[command]["parts"] if part in options
                 for flag in (part, *options[part].get("children", []))]
        return Table(("Option",), [(cli.option_text(options, flag),) for flag in flags], sources, code={"Option"})

    descriptions = data["reference"][name]
    if name == "demo_actions":
        demo = entries["demo"]
        rows = []
        for action, meaning in descriptions.items():
            spec = demo["actions"][action]
            label = f"[{action}]" if spec.get("default") else action
            entry = {"verb": f"{demo['verb']} {label}", "parts": spec["parts"]}
            rows.append((cli.invocation(options, entry), meaning))
        return Table(("Command", "Meaning"), rows, sources, code={"Command"}, markup={"Meaning"})
    if name == "exit_codes":
        return Table(("Code", "Meaning"), list(descriptions.items()), sources, markup={"Meaning"})
    if name == "environment":
        sources.append("registry/env.toml")
        with (root / sources[-1]).open("rb") as source:
            environment = tomllib.load(source)["entries"]
        rows = []
        for names, effect in descriptions.items():
            variables = names.split(", ")
            for variable in variables:
                if variable not in environment or environment[variable]["status"] != "active":
                    raise ValueError(f"Unknown or retired variable {variable}")
            rows.append((", ".join(map(md_code, variables)), effect))
        return Table(("Variable", "Effect"), rows, sources, markup={"Variable", "Effect"})
    rows = [(cli.option_text(options, flag), meaning) for flag, meaning in descriptions.items()]
    return Table(("Option", "Meaning"), rows, sources, code={"Option"}, markup={"Meaning"})
