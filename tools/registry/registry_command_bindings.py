"""Render the command bindings of Caliper Py and Caliper JS from the command table.

A binding gives each command its argument and value types in the language of
the client. It holds no transport. A client sends the request with its own
transport, thus one binding serves a synchronous and an asynchronous client.

The registry driver owns file access. These functions read only the supplied
tables and have no shared mutable state.
"""
from __future__ import annotations

import json
import math
import re
from typing import Any

if __package__:
    from . import registry_command_types as types
    from . import registry_commands
else:
    import registry_command_types as types
    import registry_commands

PYTHON_REL = "sdk/python/caliper/agent/_commands_gen.py"
TYPESCRIPT_REL = "sdk/js/commands.gen.ts"
PROBES_REL = "sdk/python/caliper/_probes_gen.py"
TRACE_DEFAULTS_REL = "sdk/python/caliper/_trace_defaults_gen.py"

IDENTIFIER_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
# `Event` is a global type of a browser, thus the event record takes another name in each binding.
FRAGMENT_NAMES = {"event": "CommandEvent"}


def _names(data: dict[str, Any]) -> types.Names:
    """Record names, with one name for each record that equals a fragment or its merge patch."""
    fragments: dict[str, str] = {}
    for name, schema in registry_commands.fragment_schemas(data).items():
        if "object" not in registry_commands.node_types(schema) or "oneOf" in schema:
            continue
        for form, suffix in ((schema, ""), (registry_commands.patch_of(schema), "Patch")):
            source = json.dumps(types.branch_schema(form, "object"), sort_keys=True)
            fragments.setdefault(source, FRAGMENT_NAMES.get(name, types.camel(name)) + suffix)
    return types.Names(fragments)


def _collect(data: dict[str, Any]) -> tuple[list[tuple[Any, types.Type, types.Type]], types.Names]:
    names = _names(data)
    out = []
    for command in registry_commands.build(data):
        args = types.read(command.args)
        value = types.read(command.value_schema)
        names.collect(args, f"{command.name} args")
        names.collect(value, f"{command.name} result")
        out.append((command, args, value))
    return out, names


def render_python(data: dict[str, Any]) -> str:
    commands, names = _collect(data)
    receipt = types.read(registry_commands.fragment_schemas(data)["job_receipt"])
    lines = [
        '"""Python types and request builders for registered commands.',
        registry_commands.BANNER,
        "",
        "One function per command builds a typed request. A client sends the",
        "request with its own transport. `Request[T]` gives the type of the reply.",
        "A `Job[T]` receipt identifies a job whose final event carries a value of type T.",
        '"""',
        "from __future__ import annotations",
        "",
        "from dataclasses import dataclass",
        "from typing import Any, Final, Generic, Literal, NotRequired, TypedDict, TypeVar",
        "",
        'T = TypeVar("T")',
        "",
        "",
        "class Job(TypedDict, Generic[T]):",
        *(f"    {field.name}: {types.python_type(field.type, names)}" for field in receipt.fields),
        "",
        "",
        "class Unset:",
        '    """The absence of an argument whose type also admits None."""',
        "",
        "",
        "UNSET: Final = Unset()",
        "",
        "",
        "@dataclass(frozen=True)",
        "class Request(Generic[T]):",
        '    """One command call."""',
        "",
        "    name: str",
        "    args: dict[str, Any]",
        "    # never: the response carries the value. always: the response carries a job",
        "    # receipt, and the done event of the job carries the value. by_step: either form.",
        '    job: Literal["never", "always", "by_step"]',
        "    # The command can refuse with command.needs_approval and an approval ID.",
        "    needs_approval: bool",
        "",
        "",
        "def _args(required: dict[str, Any], optional: dict[str, Any], nullable: dict[str, Any]) -> dict[str, Any]:",
        "    # The command layer reads a null on an optional argument as its absence,",
        "    # unless the type of the argument admits null.",
        "    out = dict(required)",
        "    out.update({key: value for key, value in optional.items() if value is not None})",
        "    out.update({key: value for key, value in nullable.items() if value is not UNSET})",
        "    return out",
        "",
    ]
    for name, record in names.order:
        fields = [(f, types.python_type(f.type, names)) for f in record.fields]
        fields = [(f, text if f.required else f"NotRequired[{text}]") for f, text in fields]
        lines.append("")
        if all(IDENTIFIER_RE.match(f.name) and f.name == types.python_name(f.name) for f, _ in fields):
            lines.append(f"class {name}(TypedDict):")
            lines.extend(f"    {f.name}: {text}" for f, text in fields)
        else:
            # A key that is a Python keyword needs the call form of TypedDict.
            lines.append(f"{name} = TypedDict({json.dumps(name)}, {{")
            lines.extend(f"    {json.dumps(f.name)}: {text}," for f, text in fields)
            lines.append("})")
        lines.append("")
    for command, args, value in commands:
        required, optional, nullable, params = [], [], [], []
        for f in sorted(args.fields, key=lambda f: not f.required):
            param = types.python_name(f.name)
            text = types.python_type(f.type, names)
            pair = f"{json.dumps(f.name)}: {param}"
            if f.required:
                required.append(pair)
                params.append(f"{param}: {text}")
            elif types.is_nullable(f.type):
                nullable.append(pair)
                params.append(f"{param}: {text} | Unset = UNSET")
            else:
                optional.append(pair)
                params.append(f"{param}: {text} | None = None")
        signature = ("*, " + ", ".join(params)) if params else ""
        value_text = types.python_type(value, names)
        result = {"never": value_text, "always": f"Job[{value_text}]",
                  "by_step": f"{value_text} | Job[{value_text}]"}[command.job]
        lines += [
            "",
            f"def {command.tool_name}({signature}) -> Request[{result}]:",
            f'    """{command.brief}"""',
            f"    return Request({json.dumps(command.name)}, "
            f"_args({{{', '.join(required)}}}, {{{', '.join(optional)}}}, {{{', '.join(nullable)}}}), "
            f"{json.dumps(command.job)}, {command.needs_approval})",
            "",
        ]
    return "\n".join(lines)


def render_probes(data: dict[str, Any]) -> str:
    """The probe names for the producer of the intervention points."""
    lines = [
        f'"""Python names of model probes in the order the model lists them. {registry_commands.BANNER}"""',
        "",
    ]
    for name, text in data["probes"].items():
        lines += [f"# {text}", f"{name.upper()} = {json.dumps(name)}"]
    return "\n".join([*lines, "", "# In the order in which a model lists them.",
                      f"PROBES = ({', '.join(name.upper() for name in data['probes'])})", ""])


def render_trace_defaults(data: dict[str, Any]) -> str:
    """Defaults of the trace commands for the model process."""
    # One trace command must define both pruning thresholds for the model process.
    matches = [
        row
        for row in registry_commands.build(data)
        if row.group == "trace"
        and "node_threshold" in row.args.get("properties", {})
        and "edge_threshold" in row.args.get("properties", {})
    ]
    if len(matches) != 1:
        raise ValueError(
            f"registry/commands.toml: expected 1 trace command with pruning thresholds, found {len(matches)}"
        )
    command = matches[0]
    props = command.args["properties"]
    values: dict[str, float] = {}
    for key in ("node_threshold", "edge_threshold"):
        prop = props.get(key)
        if not isinstance(prop, dict) or "default" not in prop:
            raise ValueError(f"registry/commands.toml: {command.name} args.{key} must define a default")
        # The schema requires a number from zero through one. Python also treats booleans as integers.
        raw = prop["default"]
        if (
            isinstance(raw, bool)
            or not isinstance(raw, (int, float))
            or not math.isfinite(float(raw))
            or not 0.0 <= float(raw) <= 1.0
        ):
            raise ValueError(
                f"registry/commands.toml: {command.name} args.{key}.default must be a finite number in [0, 1]"
            )
        values[key] = float(raw)
    lines = [
        f'"""Python defaults for trace thresholds, batch size and graph limits. {registry_commands.BANNER}"""',
        "",
    ]
    for key, value in values.items():
        lines.append(f"TRACE_{key.upper()} = {value!r}")
    # The command arguments supply the model defaults. The node and edge limits apply to the whole trace.
    for key in ("max_n_logits", "desired_logit_prob", "batch_size", "update_interval"):
        lines.append(f"TRACE_{key.upper()} = {props[key]['default']!r}")
    # With no caller cap, attribution can use the full feature budget of the trace command.
    lines.append(f"TRACE_MAX_TARGETS = {props['max_targets']['maximum']!r}")
    for key in ("trace_node_limit", "trace_edge_limit"):
        lines.append(f"{key.upper()} = {data['defaults'][key]!r}")
    return "\n".join([*lines, ""])


def render_typescript(data: dict[str, Any]) -> str:
    commands, names = _collect(data)
    receipt = types.read(registry_commands.fragment_schemas(data)["job_receipt"])
    lines = [
        "// TypeScript definitions of arguments, replies and values for registered commands.",
        f"// {registry_commands.BANNER}",
        "//",
        "// The types of each command: `args` is what the command takes, `result` is what",
        "// the response carries, and `value` is what the command produces. For a job,",
        "// `result` is the receipt and the `done` event of the job carries the `value`.",
        "",
        "declare const jobValue: unique symbol;",
        "",
        "/** The job event carries T. The receipt on the wire contains just the job ID. */",
        "export interface JobReceipt<T> {",
        "  readonly [jobValue]?: T;",
        *(f"  {field.name}: {types.typescript_type(field.type, names)};" for field in receipt.fields),
        "}",
        "",
    ]
    for name, record in names.order:
        lines.append(f"export interface {name} {{")
        for f in record.fields:
            key = f.name if IDENTIFIER_RE.match(f.name) else json.dumps(f.name)
            lines.append(f"  {key}{'' if f.required else '?'}: {types.typescript_type(f.type, names)};")
        if record.extra is not False:
            lines.append("  [key: string]: unknown;")
        lines += ["}", ""]
    lines.append("export interface Commands {")
    for command, args, value in commands:
        value_text = types.typescript_type(value, names)
        result = {"never": value_text, "always": f"JobReceipt<{value_text}>",
                  "by_step": f"{value_text} | JobReceipt<{value_text}>"}[command.job]
        args_text = types.typescript_type(args, names) if args.fields else "Record<string, never>"
        lines.append(f"  '{command.name}': {{ args: {args_text}; result: {result}; value: {value_text} }};")
    lines += ["}", "", "export type CommandName = keyof Commands;", ""]
    return "\n".join(lines)
