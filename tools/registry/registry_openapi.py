"""Render the OpenAPI 3.1 document for the commands of Caliper API."""

from __future__ import annotations

import json
import tomllib
from pathlib import Path
from typing import Any

from . import registry_commands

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
                f"The page `{product['site_doc']}` describes the reply."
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
