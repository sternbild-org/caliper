"""Read the JSON metadata schemas of Caliper Net. The codecs own the frame layout."""

from pathlib import Path
from typing import Any

if __package__:
    from . import registry_commands
else:
    import registry_commands

SOURCE = "registry/messages.toml"


def validate(data: dict[str, Any]) -> None:
    if set(data) != {"defs", "messages"} or not all(isinstance(group, dict) and group for group in data.values()):
        raise ValueError(f"{SOURCE} needs the defs and messages tables")


def documents(root: Path, data: dict[str, Any]) -> dict[str, Any]:
    """Return one self-contained draft 2020-12 document per message."""
    # Commands such as --check-retired do not need the documentation packages.
    from jsonschema import Draft202012Validator, SchemaError

    inputs = registry_commands.attach(root, data)

    def parse(group: str) -> dict[str, Any]:
        return {name: registry_commands._parse_json(text, inputs, f"{group}.{name}")
                for name, text in data[group].items()}

    def checked(name: str, schema: Any, *, message: bool = False) -> dict[str, Any]:
        document = registry_commands.check_schema(schema, name, definitions, document=True, arguments=message)
        try:
            Draft202012Validator.check_schema(document)
        except SchemaError as error:
            raise ValueError(f"{SOURCE}: {name}: {error.json_path}: {error.message}") from error
        return document

    try:
        definitions = parse("defs")
        for name, schema in definitions.items():
            checked(f"defs.{name}", schema)
        return {name: checked(name, schema, message=True) for name, schema in parse("messages").items()}
    except registry_commands.TableError as error:
        detail = str(error).removeprefix(registry_commands.SOURCE_REL)
        raise ValueError(f"{SOURCE}{detail}") from error
