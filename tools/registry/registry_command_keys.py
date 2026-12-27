"""Render C++ names and bounds for the native command handlers."""

from __future__ import annotations

import json
from typing import Any

if __package__:
    from . import registry_commands
    from .registry_binding import cpp_const_name
else:
    import registry_commands
    from registry_binding import cpp_const_name

# Each binding selects a complete schema or a record inside it. The schema
# supplies the keys, including those of the items of a list or map.
FRAGMENTS = (
    "step_summary",
)
ARGUMENTS = (
)
RESULTS = (
    "history.list", "history.undo",
)


def _record(schema: dict[str, Any]) -> dict[str, Any]:
    if "anyOf" in schema:
        schema, = (option for option in schema["anyOf"] if option.get("type") != "null")
    if "items" in schema:
        schema = schema["items"]
    if isinstance(schema.get("additionalProperties"), dict):
        schema = schema["additionalProperties"]
    return schema["properties"]


def _keys(name: str, fields: dict[str, Any]) -> list[str]:
    lines = [f"struct {name} {{"]
    for field in fields:
        lines.append(f"    static constexpr char {cpp_const_name(field)}[] = {json.dumps(field)};")
    return [*lines, "};", ""]


def render(data: dict[str, Any]) -> str:
    commands = {c.name: c for c in registry_commands.build(data)}
    fragments = registry_commands.fragment_schemas(data)
    lines = [f"// {registry_commands.BANNER}", "#pragma once", "", "namespace caliper_builder::cmd {", ""]
    for name in FRAGMENTS:
        lines.extend(_keys(cpp_const_name(name)[1:], _record(fragments[name])))
    for name in ARGUMENTS:
        lines.extend(_keys(cpp_const_name(name)[1:] + "Args", _record(commands[name].args)))
    for name in RESULTS:
        lines.extend(_keys(cpp_const_name(name)[1:] + "Result", _record(commands[name].value_schema)))
    return "\n".join([*lines, "}  // namespace caliper_builder::cmd", ""])
