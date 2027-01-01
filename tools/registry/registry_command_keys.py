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
    "png", "guard_entry",
    "guard_usage",
    "cursor_source", "diagnostic", "intervention", "intervention_point",
    "step_summary",
)
ARGUMENTS = (
    "annotation.pick", "annotation.remove", "blueprint.check", "blueprint.new", "blueprint.set_text",
    "camera.save", "chat.send", "data.import", "data.query",
    "entity.remove", "instrument.copy", "instrument.list", "instrument.rename", "instrument.save",
    "intervene.points", "layout.place", "loader.create", "loader.update", "panel.render", "piece.check",
    "program.read", "program.status", "run.action", "run.logs", "run.pause", "run.set_param",
    "run.start", "run.stop", "selection.input", "selection.set", "session.close",
    "catalog.list", "catalog.sample",
)
RESULTS = (
    "app.detach", "app.open_tab", "app.decide_save", "app.stop_instrument", "capture.frame",
    "chat.get",
    "app.launch",
    "instrument.list",
    "blueprint.check", "blueprint.validate", "catalog.list", "data.import", "events.wait",
    "instrument.open", "instrument.save", "panel.data", "piece.check", "piece.copy", "piece.list",
    "piece.remove", "piece.save", "piece.show", "piece.update", "preview.begin", "preview.commit",
    "preview.diff", "preview.discard", "program.read", "state.get",
    "history.list", "history.undo",
)


def _record(schema: dict[str, Any]) -> dict[str, Any]:
    # An optional record has a null alternative. Only the record declares field names.
    if "anyOf" in schema:
        schema, = (option for option in schema["anyOf"] if option.get("type") != "null")
    if "items" in schema:
        schema = schema["items"]
    if isinstance(schema.get("additionalProperties"), dict):
        schema = schema["additionalProperties"]
    return schema["properties"]


# Only these fields supply constants in addition to their JSON names.
VALUES = {
    "AppDetachResult": ("end",),
    "BlueprintCheckArgs": ("sizes",),
    "BlueprintCheckGesture": ("op", "button", "dt", "fx", "fy", "fx2", "fy2"),
    "InstrumentListResult": ("origin",),
    "LayoutPlaceArgs": ("where",),
    "PageSave": ("state",),
    "PanelDataResult": ("kind",),
    "PieceCheckArgs": ("headers",),
    "RunLogsArgs": ("lines",),
    "RunPauseArgs": ("op",),
    "RunStartArgs": ("kind",),
    "RunStopArgs": ("kill_after_s",),
    "SelectionInputArgs": ("kind",),
    "SelectionSetArgs": ("item",),
    "SessionCloseArgs": ("end",),
    "CatalogListArgs": ("limit",),
    "CatalogSampleArgs": ("limit",),
}


# A handler can read the same key from more than one child record.
CHILDREN = {
    "blueprint.check": ("lint", "panels", "replay", "checks"),
    "data.import": ("loaders", "refused"),
    "instrument.list": ("instruments",),
    "panel.data": ("state", "source_gate"),
    "piece.check": ("passes", "headers"),
    "program.read": ("kept",),
    "state.get": ("states",),
}


def _keys(name: str, fields: dict[str, Any]) -> list[str]:
    lines = [f"struct {name} {{"]
    for field, prop in fields.items():
        key = cpp_const_name(field)
        lines.append(f"    static constexpr char {key}[] = {json.dumps(field)};")
        if field not in VALUES.get(name, ()):
            continue
        for value in prop.get("enum", ()):
            member = key + cpp_const_name(value)[1:]
            lines.append(f"    static constexpr char {member}[] = {json.dumps(value)};")
        for attr in ("minimum", "maximum", "default", "minItems", "maxItems"):
            if attr in prop:
                suffix = attr[0].upper() + attr[1:]
                value = float(prop[attr]) if prop["type"] == "number" else prop[attr]
                if name == "BlueprintCheckGesture" and field in ("fx", "fy", "fx2", "fy2"):
                    # The renderer clamps the fractional coordinates as floats.
                    lines.append(f"    static constexpr float {key}{suffix} = {value}f;")
                elif isinstance(value, str):
                    lines.append(f"    static constexpr char {key}{suffix}[] = {json.dumps(value)};")
                else:
                    lines.append(f"    static constexpr auto {key}{suffix} = {json.dumps(value)};")
    return [*lines, "};", ""]


def render(data: dict[str, Any]) -> str:
    commands = {c.name: c for c in registry_commands.build(data)}
    fragments = registry_commands.fragment_schemas(data)
    lines = ["// Native command handlers use these field names and bounds from the command schemas.",
             f"// {registry_commands.BANNER}", "#pragma once", "", "namespace caliper_builder::cmd {", ""]
    for name in FRAGMENTS:
        lines.extend(_keys(cpp_const_name(name)[1:], _record(fragments[name])))
    for name in ARGUMENTS:
        lines.extend(_keys(cpp_const_name(name)[1:] + "Args", _record(commands[name].args)))
    check = _record(commands["blueprint.check"].args)
    lines.extend(_keys("BlueprintCheckGesture", _record(check["gestures"])))
    panel = _record(commands["panel.create"].args)
    lines.extend(_keys("PanelPlacement", {"place": panel["place"], **_record(panel["place"])}))
    for name in RESULTS:
        fields = _record(commands[name].value_schema)
        keys = fields.copy()
        for child in CHILDREN.get(name, ()):
            keys.update(_record(fields[child]))
        lines.extend(_keys(cpp_const_name(name)[1:] + "Result", keys))

    chat = _record(commands["chat.get"].value_schema)
    item = _record(chat["items"])
    lines.extend(_keys("ChatPlanEntry", _record(item["plan"])))

    # Page snapshots also contain records for other clients. Bind only
    # the run, the stroke receipt and the piece for the native readers.
    page = _record(commands["page.snapshot"].value_schema)
    lines.extend(_keys("PageSave", _record(page["save"])))
    ink = _record(page["ink"])
    blueprint = _record(page["blueprint"])
    snapshot = {"run": page["run"], **_record(page["run"]), **_record(ink["taken"]), **_record(blueprint["pieces"])}
    lines.extend(_keys("PageSnapshotResult", snapshot))
    lines.extend(_keys("BlueprintEditResult", _record(commands["blueprint.set_text"].value_schema)))
    return "\n".join([*lines, "}  // namespace caliper_builder::cmd", ""])
