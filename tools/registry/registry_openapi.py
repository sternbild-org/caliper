"""Render the OpenAPI 3.1 document for the commands of Caliper API.

The docs build publishes the document. Run `python -m tools.registry.registry_openapi --check <file>`
to compare a published file with the command table.
"""

from __future__ import annotations

import argparse
import json
import sys
import tomllib
from pathlib import Path
from typing import Any

from . import registry, registry_commands

DOCUMENT_REL = "reference/caliper-api.openapi.json"


def _operations(data: dict[str, Any]) -> tuple[dict, dict]:
    """Use the command table alone for the operations and result schemas."""
    versions = data["_versions"]["entries"]
    prefix = versions["http_api_prefix"]["value"]
    paths = {}
    schemas = {}
    for command in registry_commands.build(data):
        paths[f"/{prefix}/commands/{command.name}"] = {
            "post": {
                "operationId": command.name,
                "summary": command.brief,
                "description": command.summary,
                "tags": [command.group],
                "requestBody": {
                    "required": True,
                    "content": {"application/json": {"schema": command.args}},
                },
            }
        }
        # The table declares result values. The HTTP response envelope has no shared declaration.
        schemas[f"{command.name}.result"] = command.result
        if command.job_result is not None:
            schemas[f"{command.name}.job_result"] = command.job_result

    return paths, schemas


def render(data: dict[str, Any], root: Path = Path(__file__).resolve().parents[2]) -> str:
    """Only the published document needs the product title and reference page."""
    with (root / "registry/names.toml").open("rb") as source:
        product = tomllib.load(source)["products"]["http_api"]
    versions = data["_versions"]["entries"]
    paths, schemas = _operations(data)
    document = {
        "openapi": "3.1.0",
        "info": {
            "title": product["title"],
            "version": versions["product"]["value"],
            "description": (
                "Each path represents one command. "
                "The schema `<command>.result` describes the value in the reply. "
                "The schema `<command>.job_result` describes the final value of a job. "
                f"The page `{product['site_doc']}` describes the reply. "
                "Caliper App does not serve this document."
            ),
        },
        "tags": [
            {"name": name, "description": group["summary"]}
            for name, group in data["groups"].items()
        ],
        "paths": paths,
        "components": {"schemas": schemas},
    }
    return json.dumps(document, indent=2, ensure_ascii=False) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", type=Path, required=True, metavar="FILE", help="the published document")
    published = parser.parse_args(argv).check
    root = Path(__file__).resolve().parents[2]
    if not published.is_file():
        print(f"{published}: the docs build published no OpenAPI document", file=sys.stderr)
        return 1
    if published.read_text(encoding="utf-8") != render(registry.load_registry(root, "commands"), root):
        print(f"{published}: differs from registry/commands.toml", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
