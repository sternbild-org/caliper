"""The type model of the command table, and its forms for each client language.

A schema of the table is JSON Schema in the subset of the command layer. This
module reads a schema node as one type of a small model, and each generated
surface writes that type in its own language. The model has nine kinds:

    any       A value of any JSON type.
    null      The JSON null.
    string, integer, number, boolean
              A scalar. An enum limits it to listed values.
    array     A list of items of one type.
    record    An object. Its fields are named, and each is required or
              optional. `extra` says what other keys it takes: none, any, or
              values of one type.
    union     One of two or more types. A type list such as
              ["integer", "null"] and a `oneOf` are both unions.

The limits of a value (minimum, pattern, maxLength and so on) are not part of
its type. They stay with the branch that they constrain, the command layer
checks them, and the generated text shows them in comments.
"""
from __future__ import annotations

import json
import keyword
import re
from dataclasses import dataclass
from typing import Any

SCALARS = ("string", "integer", "number", "boolean")
# A keyword constrains the values of these JSON types only.
BRANCH_KEYWORDS = {
    "string": ("minLength", "maxLength", "pattern"),
    "integer": ("minimum", "maximum"),
    "number": ("minimum", "maximum"),
    "boolean": (),
    "null": (),
    "array": ("items", "minItems", "maxItems"),
    "object": ("properties", "required", "additionalProperties"),
}
NOTES = ("description", "title", "default")


@dataclass(frozen=True)
class Field:
    name: str
    type: "Type"
    required: bool
    description: str


@dataclass(frozen=True)
class Type:
    kind: str
    # The keywords of the schema node that constrain this type.
    limits: tuple[tuple[str, Any], ...] = ()
    enum: tuple[Any, ...] | None = None
    item: "Type | None" = None
    fields: tuple[Field, ...] = ()
    # For a record: False for no other keys, True for any, or the type of each other value.
    extra: "Type | bool" = False
    options: tuple["Type", ...] = ()
    # The schema node of this type alone, for the name of a record.
    source: str = ""


def _enum_of(values: list[Any], kind: str) -> tuple[Any, ...] | None:
    """The values of an enum that have the JSON type `kind`."""

    def fits(value: Any) -> bool:
        if kind == "null":
            return value is None
        if kind == "boolean":
            return isinstance(value, bool)
        if kind == "string":
            return isinstance(value, str)
        if kind == "integer":
            return isinstance(value, int) and not isinstance(value, bool)
        if kind == "number":
            return isinstance(value, (int, float)) and not isinstance(value, bool)
        return False

    return tuple(value for value in values if fits(value))


def branch_schema(node: dict[str, Any], kind: str) -> dict[str, Any]:
    """The part of a schema node that describes its values of one JSON type."""
    out: dict[str, Any] = {"type": kind}
    for key in BRANCH_KEYWORDS[kind]:
        if key in node:
            out[key] = node[key]
    if "enum" in node and kind not in ("array", "object"):
        values = _enum_of(node["enum"], kind)
        if values and kind != "null":
            out["enum"] = list(values)
    return out


def read(node: dict[str, Any]) -> Type:
    """The type of a schema node."""
    if "oneOf" in node:
        return Type("union", options=tuple(read(alternative) for alternative in node["oneOf"]))
    kinds = node.get("type")
    if kinds is None:
        return Type("any")
    if isinstance(kinds, str):
        return _read_branch(branch_schema(node, kinds))
    return Type("union", options=tuple(_read_branch(branch_schema(node, kind)) for kind in kinds))


def _read_branch(node: dict[str, Any]) -> Type:
    kind = node["type"]
    source = json.dumps(node, sort_keys=True)
    if kind == "null":
        return Type("null")
    if kind in SCALARS:
        limits = tuple((key, node[key]) for key in BRANCH_KEYWORDS[kind] if key in node)
        return Type(kind, limits=limits, enum=tuple(node["enum"]) if "enum" in node else None)
    if kind == "array":
        limits = tuple((key, node[key]) for key in ("minItems", "maxItems") if key in node)
        return Type("array", limits=limits, item=read(node["items"]) if "items" in node else Type("any"))
    required = set(node.get("required", ()))
    fields = tuple(Field(name, read(prop), name in required, prop.get("description", ""))
                   for name, prop in node.get("properties", {}).items())
    extra_node = node.get("additionalProperties", True)  # JSON Schema leaves an object open by default.
    extra: Type | bool = read(extra_node) if isinstance(extra_node, dict) else bool(extra_node)
    return Type("record", fields=fields, extra=extra, source=source)


def single_type_schema(node: Any) -> Any:
    """A schema with the same values in which each node names at most one type.

    Some tool clients refuse a `type` that is a list. A node with a type list
    becomes an `anyOf` with one alternative per type. The keywords of each
    type go to its alternative, and the description stays on the node.
    """
    if isinstance(node, list):
        return [single_type_schema(item) for item in node]
    if not isinstance(node, dict):
        return node
    out = dict(node)
    for key in ("items", "additionalProperties"):
        if isinstance(out.get(key), dict):
            out[key] = single_type_schema(out[key])
    if isinstance(out.get("properties"), dict):
        out["properties"] = {name: single_type_schema(prop) for name, prop in out["properties"].items()}
    if "oneOf" in out:
        out["oneOf"] = [single_type_schema(alternative) for alternative in out["oneOf"]]
    kinds = out.get("type")
    if not isinstance(kinds, list):
        return out
    if len(kinds) == 1:
        out["type"] = kinds[0]
        return out
    notes = {key: out[key] for key in NOTES if key in out}
    return {"anyOf": [branch_schema(out, kind) for kind in kinds], **notes}


def is_nullable(t: Type) -> bool:
    return t.kind == "union" and any(option.kind == "null" for option in t.options)


def label(t: Type) -> str:
    """The type in words, for a reference table."""
    if t.kind == "union":
        # Parentheses keep "list of number" apart from the next option.
        parts = [f"({text})" if " of " in text else text for text in (label(option) for option in t.options)]
        return " or ".join(dict.fromkeys(parts))
    if t.kind == "array":
        return f"list of {label(t.item)}" if t.item and t.item.kind != "any" else "list"
    if t.kind == "record":
        return "object"
    if t.kind == "any":
        return "any value"
    if t.enum is not None:
        return "one of " + ", ".join(f"`{json.dumps(value)}`" for value in t.enum)
    return t.kind


def camel(text: str) -> str:
    return "".join(part[:1].upper() + part[1:] for part in re.split(r"[^A-Za-z0-9]+", text) if part)


class Names:
    """Names for the records of the generated bindings.

    A record that equals a fragment of the table takes the name of that
    fragment, thus a shared piece has one type. Each other record takes the
    name of the path that first uses it.
    """

    def __init__(self, fragments: dict[str, str]):
        # `fragments` maps the schema text of a record to the name of its fragment.
        self._fragments = fragments
        self._names: dict[str, str] = {}
        self._used: set[str] = set()
        self.order: list[tuple[str, Type]] = []

    def name(self, t: Type, path: str) -> str:
        if t.source in self._names:
            return self._names[t.source]
        base = self._fragments.get(t.source) or camel(path)
        name, count = base, 1
        while name in self._used:
            count += 1
            name = f"{base}{count}"
        self._used.add(name)
        self._names[t.source] = name
        return name

    def collect(self, t: Type, path: str) -> None:
        """Name each record under `t`, the inner records first."""
        if t.kind == "union":
            for index, option in enumerate(t.options):
                self.collect(option, path)
        elif t.kind == "array" and t.item is not None:
            self.collect(t.item, path + " item")
        elif t.kind == "record":
            if t.source in self._names:
                return
            for f in t.fields:
                self.collect(f.type, f"{path} {f.name}")
            if isinstance(t.extra, Type):
                self.collect(t.extra, path + " value")
            if t.fields:
                self.name(t, path)
                self.order.append((self._names[t.source], t))


def python_type(t: Type, names: Names) -> str:
    """The type as a Python annotation."""
    if t.kind == "any":
        return "Any"
    if t.kind == "null":
        return "None"
    if t.kind == "union":
        return " | ".join(dict.fromkeys(python_type(option, names) for option in t.options))
    if t.kind == "array":
        return f"list[{python_type(t.item, names)}]"
    if t.kind == "record":
        if t.fields:
            return names.name(t, "")
        if isinstance(t.extra, Type):
            return f"dict[str, {python_type(t.extra, names)}]"
        return "dict[str, Any]"
    if t.enum is not None:
        return "Literal[" + ", ".join(repr(value) for value in t.enum) + "]"
    return {"string": "str", "integer": "int", "number": "float", "boolean": "bool"}[t.kind]


def typescript_type(t: Type, names: Names) -> str:
    """The type as a TypeScript type."""
    if t.kind == "any":
        return "unknown"
    if t.kind == "null":
        return "null"
    if t.kind == "union":
        return " | ".join(dict.fromkeys(typescript_type(option, names) for option in t.options))
    if t.kind == "array":
        inner = typescript_type(t.item, names)
        return f"({inner})[]" if " " in inner else f"{inner}[]"
    if t.kind == "record":
        if t.fields:
            return names.name(t, "")
        if isinstance(t.extra, Type):
            return f"Record<string, {typescript_type(t.extra, names)}>"
        return "Record<string, unknown>"
    if t.enum is not None:
        return " | ".join(json.dumps(value) for value in t.enum)
    return {"string": "string", "integer": "number", "number": "number", "boolean": "boolean"}[t.kind]


def python_name(name: str) -> str:
    """A field or parameter name that Python accepts."""
    return name + "_" if keyword.iskeyword(name) else name
