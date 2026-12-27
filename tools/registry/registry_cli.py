"""Declarations of Caliper CLI invocations and their shared options."""

from __future__ import annotations

import re
from typing import Any

CLI_TOML_REL = "registry/cli.toml"


def _text(value: Any) -> bool:
    return isinstance(value, str) and bool(value) and value == value.strip() and value.isprintable()


def _row(name: str, row: Any, keys: set[str]) -> None:
    if not isinstance(row, dict) or not row:
        raise ValueError(f"{CLI_TOML_REL}: {name} must be a nonempty table")
    if unknown := row.keys() - keys:
        raise ValueError(f"{CLI_TOML_REL}: {name} has unknown keys: {sorted(unknown)}")
    for key, value in row.items():
        if key in {"aliases", "children", "parts", "required", "wrap_before"}:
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
        elif not re.fullmatch(r"<[a-z]+>(?:\.\.\.)?|\[<[a-z]+>(?:\.\.\.)?\]", part):
            raise ValueError(f"{name}: unknown option or invalid argument {part!r}")
    return used


def validate_cli(data: dict[str, Any]) -> None:
    """Check the declaration before a renderer uses any of its references."""
    if not isinstance(data, dict) or set(data) != {"schema_version", "note", "options", "entries"}:
        raise ValueError(f"{CLI_TOML_REL} needs schema_version, note, options and entries")
    if type(data["schema_version"]) is not int or data["schema_version"] != 1:
        raise ValueError(f"{CLI_TOML_REL}: schema_version must be integer 1")
    if not _text(data["note"]):
        raise ValueError(f"{CLI_TOML_REL}: expected a single line for the usage note")
    for key in ("options", "entries"):
        if not isinstance(data[key], dict) or not data[key]:
            raise ValueError(f"{CLI_TOML_REL}: expected a nonempty {key} table")

    options = data["options"]
    for flag, option in options.items():
        _row(flag, option, {"value", "repeat", "default", "aliases", "children"})
        if not re.fullmatch(r"--[a-z][a-z0-9-]*", flag):
            raise ValueError(f"Invalid option name {flag!r}")
        for key in ("value", "default"):
            if key in option and not _text(option[key]):
                raise ValueError(f"{flag}.{key} needs a single line of text")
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
        # Two forms of setup differ by a required flag.
        signature = (verb, required)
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
