"""Declarations of Caliper CLI invocations and their shared options."""

from __future__ import annotations

import json
import re
from typing import Any

CLI_TOML_REL = "registry/cli.toml"
CLI_HEADER_REL = "src/cli/usage_gen.h"


def _text(value: Any) -> bool:
    return isinstance(value, str) and bool(value) and value == value.strip() and value.isprintable()


def _row(name: str, row: Any, keys: set[str]) -> None:
    if not isinstance(row, dict) or not row:
        raise ValueError(f"{CLI_TOML_REL}: {name} must be a nonempty table")
    if unknown := row.keys() - keys:
        raise ValueError(f"{CLI_TOML_REL}: {name} has unknown keys: {sorted(unknown)}")
    for key, value in row.items():
        if key in {"aliases", "children", "parts", "required", "wrap_before", "enum"}:
            if not isinstance(value, list) or not all(map(_text, value)) or len(set(value)) != len(value):
                raise ValueError(f"{name}.{key} must list distinct words")
        elif key in {"builder", "repeat"} and type(value) is not bool:
            raise ValueError(f"{name}.{key} must be a boolean")


def _parts(name: str, row: dict, options: dict) -> set[str]:
    if "parts" not in row:
        raise ValueError(f"{name} needs parts")
    used = set()
    for part in row["parts"]:
        if part in options:
            used.add(part)
        elif not re.fullmatch(r"(\[)?<[a-z]+(?:\|[a-z]+)*>(?:\.\.\.)?(?(1)\])", part):
            raise ValueError(f"{name}: unknown option or invalid argument {part!r}")
    return used


def validate_cli(data: dict[str, Any]) -> None:
    """Check the declaration before a renderer uses any of its references."""
    keys = {"schema_version", "note", "options", "entries", "reference"}
    if not isinstance(data, dict) or set(data) != keys:
        raise ValueError(f"{CLI_TOML_REL} needs schema_version, note, options, entries and reference")
    if type(data["schema_version"]) is not int or data["schema_version"] != 1:
        raise ValueError(f"{CLI_TOML_REL}: schema_version must be integer 1")
    if not _text(data["note"]):
        raise ValueError(f"{CLI_TOML_REL}: expected a single line for the usage note")
    for key in ("options", "entries"):
        if not isinstance(data[key], dict) or not data[key]:
            raise ValueError(f"{CLI_TOML_REL}: expected a nonempty {key} table")

    options = data["options"]
    for flag, option in options.items():
        _row(flag, option, {"value", "repeat", "default", "aliases", "children", "enum", "minimum", "maximum"})
        if not re.fullmatch(r"--[a-z][a-z0-9-]*", flag):
            raise ValueError(f"Invalid option name {flag!r}")
        for key in ("value", "default"):
            if key in option and not _text(option[key]):
                raise ValueError(f"{flag}.{key} needs a single line of text")
        if "value" not in option and option.keys() & {"enum", "minimum", "maximum"}:
            raise ValueError(f"{flag} needs a value to constrain")
        if option.get("enum") == []:
            raise ValueError(f"{flag}.enum needs at least one choice")
        for key in ("minimum", "maximum"):
            if key in option and type(option[key]) is not int:
                raise ValueError(f"{flag}.{key} must be an integer")
        if "minimum" in option and "maximum" in option and option["minimum"] > option["maximum"]:
            raise ValueError(f"{flag} has an empty range")
    for flag, option in options.items():
        for child in option.get("children", []):
            if child not in options or options[child].get("children"):
                raise ValueError(f"{flag}: expected a declared leaf option, got {child!r}")

    seen = set()
    used = set()
    for name, row in data["entries"].items():
        _row(name, row, {"verb", "parts", "aliases", "required", "wrap_before", "builder", "actions"})
        verb = row.get("verb")
        if verb != "" and not _text(verb):
            raise ValueError(f"{name} needs a verb or the empty string for app startup")
        flags = _parts(name, row, options)
        required = frozenset(row.get("required", []))
        if not required <= flags or not set(row.get("wrap_before", [])) <= flags:
            raise ValueError(f"{name}: required and wrap_before must refer to options of this invocation")
        # Two forms of setup differ by a required flag or by their arguments.
        arguments = tuple(part.strip("[]") for part in row["parts"] if part not in options)
        signature = (verb, required, arguments)
        if signature in seen:
            raise ValueError(f"{name}: duplicate invocation of {verb!r}")
        seen.add(signature)
        used.update(flags)
        for flag in flags:
            used.update(options[flag].get("children", []))
        if "actions" in row:
            actions = row["actions"]
            if not isinstance(actions, dict) or not actions:
                raise ValueError(f"{name} needs a nonempty actions table")
            action_flags = set()
            for action, spec in actions.items():
                _row(action, spec, {"parts", "default"})
                if not _text(action) or type(spec.get("default", False)) is not bool:
                    raise ValueError(f"{name}: invalid action {action!r}")
                action_flags.update(_parts(action, spec, options))
            if sum(spec.get("default", False) for spec in actions.values()) != 1:
                raise ValueError(f"{name} needs one default action")
            if action_flags != flags:
                raise ValueError(f"{name}: action options differ from the grouped options")
    if unused := options.keys() - used:
        raise ValueError(f"Unused options: {sorted(unused)}")

    reference = data["reference"]
    tables = {"api", "setup", "demo_actions", "demo_options", "exit_codes", "environment"}
    if not isinstance(reference, dict) or reference.keys() != tables:
        raise ValueError(f"{CLI_TOML_REL}: expected reference tables {sorted(tables)}")
    for table, rows in reference.items():
        if not isinstance(rows, dict) or not rows or not all(_text(k) and _text(v) for k, v in rows.items()):
            raise ValueError(f"reference.{table} needs names and single-line descriptions")
    entries = data["entries"]
    demo = entries.get("demo", {})
    setup = {flag for row in entries.values() if row["verb"] == "setup"
             for flag in row["parts"] if flag in options}
    groups = {
        "api": {"--api", *options.get("--api", {}).get("children", [])},
        "setup": setup,
        "demo_actions": set(demo.get("actions", {})),
        "demo_options": set(demo.get("parts", [])),
    }
    for table, names in groups.items():
        if difference := reference[table].keys() ^ names:
            raise ValueError(f"reference.{table}: descriptions differ from the invocation: {sorted(difference)}")


def option_text(options: dict, name: str) -> str:
    """Spell an option with its value, without the optional brackets."""
    value = options[name].get("value")
    return f"{name} {value}" if value else name


def _part(options: dict, part: str, required: list[str]) -> str:
    if part not in options:
        return part
    option = options[part]
    text = option_text(options, part)
    for child in option.get("children", []):
        text += f" [{option_text(options, child)}]"
    if part not in required:
        text = f"[{text}]"
    return text + ("..." if option.get("repeat") else "")


def _command(entry: dict) -> str:
    return "caliper" + (" " + entry["verb"] if entry["verb"] else "")


def invocation(options: dict, entry: dict, *, wrap: bool = False) -> str:
    """Render one invocation for the reference or the terminal."""
    prefix = _command(entry)
    text = prefix
    if "actions" in entry:
        choices = []
        for name, action in entry["actions"].items():
            arguments = [part for part in action["parts"] if part not in options]
            choices.append(" ".join([name, *arguments]))
        text += " [" + " | ".join(choices) + "]"
    for part in entry["parts"]:
        if wrap and part in entry.get("wrap_before", []):
            # Continuations start in the column of the first argument.
            text += "\n" + " " * (len("usage: ") + len(prefix))
        text += " " + _part(options, part, entry.get("required", []))
    return text


def render_cli_header(data: dict[str, Any]) -> str:
    lines = [
        "#pragma once",
        f"// Generated from {CLI_TOML_REL}. Do not edit by hand.",
        "",
        "namespace caliper_host {",
        "",
    ]
    # The app and the CLI append the missing features or a demo ID to the command.
    setup = _command(data["entries"]["setup_features"])
    lines.append(f'inline constexpr char kSetupPrefix[] = {json.dumps(setup + " ")};')
    demo = data["entries"]["demo"]
    for name, action in demo["actions"].items():
        if action.get("default"):
            continue
        command = f"{_command(demo)} {name} "
        lines.append(f'inline constexpr char kDemo{name.title()}Prefix[] = {json.dumps(command)};')
        lines.append(f'inline constexpr char kDemo{name.title()}Label[] = {json.dumps(name.title())};')
    lines.extend(["", "inline constexpr char kUsageText[] ="])
    prefix = "usage: "
    for entry in data["entries"].values():
        if entry.get("builder"):
            lines.append("#ifdef CALIPER_WITH_BUILDER")
        for line in invocation(data["options"], entry, wrap=True).splitlines():
            lines.append("    " + json.dumps(prefix + line + "\n"))
            prefix = ""
        prefix = " " * len("usage: ")
        if entry.get("builder"):
            lines.append("#endif")
    lines.append("    " + json.dumps(prefix + data["note"] + "\n") + ";")
    return "\n".join([*lines, "", "} // namespace caliper_host", ""])
