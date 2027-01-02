#!/usr/bin/env python3
"""Validate, generate, and check copies for the Caliper registry files under registry/.

Usage:
    python3 tools/registry/registry.py [--check | --write] [--root <repo>] [registry]
    python3 tools/registry/registry.py --check-retired [--base <commit>] [--root <repo>]
    python3 tools/registry/registry.py --retired-uses [--root <repo>]

Exit status: 0 when all selected registry files match (or after --write), 1 on drift,
2 on bad input. --check-retired exits 1 when a retired word has more uses than at
the base commit, and 2 when it cannot read the base commit.
"""
from __future__ import annotations

import argparse
import ast
import bisect
import datetime
import json
import math
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import tomllib
from collections import Counter
from collections.abc import Callable, Iterable, Iterator
from dataclasses import dataclass
from itertools import accumulate
from typing import Any

if __package__:
    from .registry_markdown import md_cell, md_code, md_markup
    from .registry_binding import (
        REGISTRIES_INDEX_REL,
        VERSIONS_CMAKE_REL,
        VERSIONS_CPP_REL,
        VERSIONS_PYTHON_REL,
        VERSIONS_TS_REL,
        render_registries_index,
        render_versions_cmake,
        render_versions_cpp,
        render_versions_python,
        render_versions_ts,
    )
else:
    from registry_markdown import md_cell, md_code, md_markup
    from registry_binding import (
        REGISTRIES_INDEX_REL,
        VERSIONS_CMAKE_REL,
        VERSIONS_CPP_REL,
        VERSIONS_PYTHON_REL,
        VERSIONS_TS_REL,
        render_registries_index,
        render_versions_cmake,
        render_versions_cpp,
        render_versions_python,
        render_versions_ts,
    )

if __package__:
    from .registry_env_binding import (
        ENV_HEADER_REL,
        ENV_PYTHON_REL,
        ENV_TS_REL,
        env_cpp_const_name,
        render_env_cmake,
        render_env_tools,
        render_env_shell,
        render_env_header,
        render_env_python,
        render_env_ts,
        render_env_web,
    )
else:
    from registry_env_binding import (
        ENV_HEADER_REL,
        ENV_PYTHON_REL,
        ENV_TS_REL,
        env_cpp_const_name,
        render_env_cmake,
        render_env_tools,
        render_env_shell,
        render_env_header,
        render_env_python,
        render_env_ts,
        render_env_web,
    )

if __package__:
    from .registry_codes import (
        CODES_DOC_REL,
        CODES_HEADER_REL,
        CODES_PYTHON_REL,
        CODES_TS_REL,
        check_codes,
        render_codes_doc,
        render_codes_header,
        render_codes_python,
        render_codes_ts,
        validate_codes,
    )
else:
    from registry_codes import (
        CODES_DOC_REL,
        CODES_HEADER_REL,
        CODES_PYTHON_REL,
        CODES_TS_REL,
        check_codes,
        render_codes_doc,
        render_codes_header,
        render_codes_python,
        render_codes_ts,
        validate_codes,
    )

if str(pathlib.Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2]))
from tools.boundaries import git_base  # noqa: E402

if __package__:
    from .registry_examples import attach_demo_versions, validate_examples, validate_examples_paths
else:
    from registry_examples import attach_demo_versions, validate_examples, validate_examples_paths

if __package__:
    from .registry_demos import (
        DEMOS_HEADER_REL,
        DEMOS_JSON_REL,
        DEMOS_PYTHON_REL,
        check_demos_copies,
        render_demos_header,
        render_demos_json,
        render_demos_python,
        validate_demos,
        validate_demos_paths,
    )
else:
    from registry_demos import (
        DEMOS_HEADER_REL,
        DEMOS_JSON_REL,
        DEMOS_PYTHON_REL,
        check_demos_copies,
        render_demos_header,
        render_demos_json,
        render_demos_python,
        validate_demos,
        validate_demos_paths,
    )

if __package__:
    from .registry_cli import CLI_HEADER_REL, render_cli_header, validate_cli
else:
    from registry_cli import CLI_HEADER_REL, render_cli_header, validate_cli

if __package__:
    from .registry_offerings import (
        INTERFACE_SITE_KEYS,
        validate_names_interface_paths,
        validate_names_interfaces,
        validate_offerings,
        validate_offerings_paths,
    )
else:
    from registry_offerings import (
        INTERFACE_SITE_KEYS,
        validate_names_interface_paths,
        validate_names_interfaces,
        validate_offerings,
        validate_offerings_paths,
    )

if __package__:
    from . import registry_command_bindings, registry_command_docs, registry_command_keys
    from . import registry_commands, registry_devices, registry_events, registry_messages
else:
    import registry_command_bindings
    import registry_command_docs
    import registry_command_keys
    import registry_commands
    import registry_devices
    import registry_events
    import registry_messages

REGISTRY_DIR_REL = "registry"
KNOWN_REGISTRIES: tuple[str, ...] = (
    "versions",
    "env",
    "names",
    "limits",
    "examples",
    "codes",
    "demos",
    "offerings",
    "devices",
    "events",
    "messages",
    "commands",
    "cli",
    "system_differences",
)

ALLOWED_CAPTURE_GROUPS: frozenset[str] = frozenset({"value", "major", "minor", "patch"})
VALID_STATUSES: frozenset[str] = frozenset({"active", "retired"})
COPY_SPEC_KEYS: frozenset[str] = frozenset({"file", "pattern"})
VERSIONS_ENTRY_KEYS: frozenset[str] = frozenset(
    {"title", "value", "summary", "source", "status", "replaced_by", "copies"}
)

VERSIONS_DOC_REL = "docs/development/compatibility-and-epochs.md"
VERSIONS_BEGIN_MARKER = "<!-- BEGIN generated versions -->"
VERSIONS_END_MARKER = "<!-- END generated versions -->"

ENV_DOC_REL = "docs/reference/folders-and-environment.md"
ENV_TOP_LEVEL_KEYS: frozenset[str] = frozenset({"schema_version", "false_positives", "entries"})
ENV_ENTRY_KEYS: frozenset[str] = frozenset(
    {"type", "default", "area", "config", "bindings", "summary", "source", "status", "replaced_by", "copies"}
)
ENV_TYPES: frozenset[str] = frozenset({"bool", "int", "float", "string", "path", "path_list"})
ENV_AREAS: tuple[str, ...] = ("host", "renderer", "examples", "test", "python", "memory")
ENV_VAR_NAME_RE = re.compile(r"^CALIPER_[A-Z0-9_]+\Z")
ENV_FALSE_POSITIVE_KEY_RE = re.compile(r"^CALIPER_[A-Z0-9_]*\Z")
ENV_SCAN_DIRS: tuple[str, ...] = ("src", "sdk/python", "tools/bench", "sdk/js", "web/src", "sdk/c/include", "sdk/instrument", "tests/support/builder")
ENV_SCAN_SUFFIXES: frozenset[str] = frozenset(
    {".c", ".cc", ".cpp", ".cu", ".h", ".hpp", ".mm", ".py", ".ts", ".mts", ".js", ".mjs"}
)
ENV_JS_TS_SUFFIXES: frozenset[str] = frozenset({".ts", ".mts", ".js", ".mjs"})
ENV_SKIP_DIR_PARTS: frozenset[str] = frozenset({"__pycache__", "node_modules"})
ENV_SKIP_REL_FILES: frozenset[str] = frozenset(
    {
        "src/core/names_gen.h",
        "sdk/python/caliper/_names_gen.py",
        "sdk/js/names.gen.ts",
        ENV_HEADER_REL,
        ENV_PYTHON_REL,
        ENV_TS_REL,
        CODES_HEADER_REL,
        CODES_PYTHON_REL,
        CODES_TS_REL,
        DEMOS_HEADER_REL,
        DEMOS_PYTHON_REL,
    }
)
ENV_LITERAL_TOKEN_RE = re.compile(r"\b(CALIPER_[A-Z0-9_]*)\b")
ENV_JS_PROCESS_ENV_RE = re.compile(r"\bprocess\s*\.\s*env\s*(?:\?\.|\.)\s*(CALIPER_[A-Z0-9_]+)\b")
_CPP_RAW_STRING_RE = re.compile(r'(?:u8|[LuU])?R"([^()\\\s]{0,16})\(')
_HEX_DIGITS = frozenset("0123456789abcdefABCDEF")
_OCT_DIGITS = frozenset("01234567")
_SIMPLE_ESCAPES: dict[str, str] = {
    "n": "\n",
    "r": "\r",
    "t": "\t",
    "a": "\a",
    "b": "\b",
    "f": "\f",
    "v": "\v",
    "\\": "\\",
    '"': '"',
    "'": "'",
    "`": "`",
    "?": "?",
}
_JS_REGEX_KEYWORDS: frozenset[str] = frozenset(
    {
        "return",
        "case",
        "throw",
        "in",
        "of",
        "typeof",
        "void",
        "delete",
        "await",
        "yield",
        "new",
        "else",
        "do",
    }
)

NAMES_HEADER_REL = "src/core/names_gen.h"
NAMES_PYTHON_REL = "sdk/python/caliper/_names_gen.py"
NAMES_TS_REL = "sdk/js/names.gen.ts"
NAMES_DOC_REL = "docs/reference/naming.md"
NAMES_GLOSSARY_DOC_REL = "docs/reference/glossary.md"
NAMES_GLOSSARY_BEGIN_MARKER = "<!-- BEGIN generated glossary products -->"
NAMES_GLOSSARY_END_MARKER = "<!-- END generated glossary products -->"
NAMES_GLOSSARY_TERMS_BEGIN_MARKER = "<!-- BEGIN generated glossary terms -->"
NAMES_GLOSSARY_TERMS_END_MARKER = "<!-- END generated glossary terms -->"
NAMES_REGISTRY_REL = "registry/names.toml"

NAMES_REQUIRED_TOP_LEVEL_KEYS: frozenset[str] = frozenset(
    {"schema_version", "products", "kinds", "fixed", "terms", "retired"}
)
NAMES_TOP_LEVEL_KEYS: frozenset[str] = NAMES_REQUIRED_TOP_LEVEL_KEYS | frozenset({"interfaces", "dependabot"})
NAMES_PRODUCT_KEYS: frozenset[str] = (
    frozenset({"title", "code_names", "glossary", "summary", "source", "status", "copies"})
    | INTERFACE_SITE_KEYS
)
NAMES_KIND_KEYS: frozenset[str] = frozenset(
    {
        "title",
        "separator",
        "pattern",
        "examples",
        "allowed_exceptions",
        "summary",
        "source",
        "status",
        "copies",
    }
)
NAMES_FIXED_KEYS: frozenset[str] = frozenset(
    {"category", "value", "summary", "source", "status", "copies"}
)
NAMES_TERM_KEYS: frozenset[str] = frozenset({"term", "summary", "source", "status", "copies"})
NAMES_RETIRED_KEYS: frozenset[str] = frozenset(
    {
        "term",
        "names",
        "renaming",
        "retired_on",
        "case_sensitive",
        "allowed_paths",
        "summary",
        "source",
        "status",
        "replaced_by",
        "copies",
    }
)
NAMES_FIXED_CATEGORIES: frozenset[str] = frozenset(
    {"prefix", "bundle", "element", "program", "extension"}
)
NAMES_PY_RESERVED_CONSTS: frozenset[str] = frozenset(
    {"PRODUCTS", "PRODUCT_TITLES", "FIXED"}
)
NAMES_ENTRY_ID_RE = re.compile(r"^[a-z][a-z0-9_]*\Z")
NAMES_DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}\Z")
NAMES_PROGRAM_RE = re.compile(r"^(?:caliper|caliper-[a-z0-9]+(?:-[a-z0-9]+)*)\Z")
NAMES_ELEMENT_RE = re.compile(r"^caliper-[a-z0-9]+(?:-[a-z0-9]+)*\Z")
NAMES_ENV_VAR_RULE_RE = re.compile(r"^CALIPER_[A-Z0-9]+(?:_[A-Z0-9]+)+\Z")
NAMES_MANIFEST_ID_RE = re.compile(
    r"^ai\.caliperapp\.(?:test\.[a-z0-9]+(?:-[a-z0-9]+)*|[a-z0-9]+(?:-[a-z0-9]+)*)\Z"
)
# The scan for retired words reads each text format that the repository tracks, tests included,
# because a retired word must leave the code, the formats, the docs and the interface text together.
# Markdown gives prose, with code blocks, inline code and comments removed, because they show names
# and not words.
NAMES_RETIRED_MARKDOWN_SUFFIXES: frozenset[str] = frozenset({".md"})
# The languages whose string literals the registry tool can read, which give the interface text.
NAMES_RETIRED_CODE_SUFFIXES: frozenset[str] = ENV_SCAN_SUFFIXES
# The data formats whose string values the registry tool can read: command tables, blueprints, manifests.
NAMES_RETIRED_DATA_SUFFIXES: frozenset[str] = frozenset({".json", ".toml"})
# These text formats have no string syntax that the tool reads, so only exact names are matched in them.
NAMES_RETIRED_NAME_ONLY_SUFFIXES: frozenset[str] = frozenset(
    {".bat", ".cmake", ".css", ".html", ".in", ".inc", ".jinja", ".jsonl", ".luau", ".sh",
     ".txt", ".wgsl", ".yaml", ".yml"}
)
NAMES_RETIRED_SCAN_SUFFIXES: frozenset[str] = (
    NAMES_RETIRED_MARKDOWN_SUFFIXES
    | NAMES_RETIRED_CODE_SUFFIXES
    | NAMES_RETIRED_DATA_SUFFIXES
    | NAMES_RETIRED_NAME_ONLY_SUFFIXES
)
NAMES_RETIRED_SKIP_DIRS: frozenset[str] = frozenset(
    {
        "third_party",  # Code and text of other projects.
        "node_modules",  # Installed packages.
        "__pycache__",  # Python byte code.
        "build",  # Local build output. No tracked folder has this name.
        "dist",  # Local package output. No tracked folder has this name.
        "out",  # Local build output. No tracked folder has this name.
    }
)
NAMES_RETIRED_SKIP_REL: frozenset[str] = frozenset(
    {
        # tools/package/build_web.py copies these bundles from web/, which the scan reads, and checks that they match.
        "sdk/python/caliper/_web",
        # Check the Docs Replay Script in .github/workflows/web.yml compares this file with the build.
        "web/docs-embed/caliper-replay.js",
        # generate.py in that folder writes these refusals from the texts of the Python codec, which the scan reads, and
        # sdk/python/tests/test_wire.py checks that they match.
        "tests/support/fixtures/wire_v3/refusals.json",
        NAMES_REGISTRY_REL,  # The source of every retired word.
        NAMES_DOC_REL,  # Generated from the registry, and it lists every retired word.
        # The tests of tools/site_lists.py hold a copy of registry/names.toml as a fixture.
        "tests/commands/tools/test_site_lists.py",
    }
)
# The tests of tools/registry/registry.py and its registry modules hold retired words in their fixtures,
# because they prove that the scan finds them. As with the registry, the words stay there by design.
NAMES_RETIRED_SKIP_TEST_PREFIX = "tests/commands/tools/test_registry"
NAMES_CMAKE_SKIP_DIRS: frozenset[str] = frozenset(
    {"third_party", "site", "docs-theme", ".git", "node_modules", "build", "dist", ".venv", "out"}
)
NAMES_WALK_SKIP_DIRS: frozenset[str] = frozenset(
    {"third_party", ".git", "node_modules", "__pycache__", "build", "dist", ".venv", "out"}
)
NAMES_TEST_TARGET_SUFFIXES: tuple[str, ...] = (
    "_tests",
    "_bench",
    "_test_child",
    "_stub_agent",
    "_parity_app",
)
_CMAKE_ADD_EXECUTABLE_RE = re.compile(
    r"\badd_executable\s*\(\s*([^\s)]+)(?:\s+([^\s)]+))?",
    re.IGNORECASE,
)
_CUSTOM_ELEMENTS_DEFINE_RE = re.compile(
    r"""\bcustomElements\s*\.\s*define\s*\(\s*['"]([^'"]+)['"]"""
)
_MD_FENCE_OPEN_RE = re.compile(r"^ {0,3}(`{3,}|~{3,})(.*)$")

LIMITS_DOC_REL = "docs/reference/limits.md"
LIMITS_PYTHON_REL = "sdk/python/caliper/_limits_gen.py"
LIMITS_TOP_LEVEL_KEYS: frozenset[str] = frozenset({"schema_version", "limit"})
LIMITS_ENTRY_KEYS: frozenset[str] = frozenset(
    {
        "summary",
        "source",
        "status",
        "replaced_by",
        "class",
        "value",
        "derive",
        "floor",
        "env",
        "copies",
    }
)
VALID_LIMIT_CLASSES: tuple[str, ...] = (
    "memory_budget",
    "result_cap",
    "wait",
    "input_safety",
    "tuning",
)
LIMITS_DYNAMIC_CLASSES: frozenset[str] = frozenset({"memory_budget", "result_cap"})
LIMITS_MEMORY_BUDGET_RULES: frozenset[str] = frozenset(
    {"ram_share", "gpu_working_set", "adapter_limit", "derived_budget"}
)
LIMITS_RESULT_CAP_RULES: frozenset[str] = frozenset(
    {"cursor_paging", "stream_parts", "retained_ring", "backpressure", "adapter_limit"}
)
LIMITS_OTHER_DERIVE_RULES: frozenset[str] = (
    LIMITS_MEMORY_BUDGET_RULES
    | LIMITS_RESULT_CAP_RULES
    | frozenset(
        {
            "silence_watchdog",
            "exponential_backoff",
            "protocol_multiple",
            "display_refresh",
            "derived",
        }
    )
)
LIMITS_FORBIDDEN_DERIVE_KEYS: frozenset[str] = frozenset(
    {
        "value",
        "bytes",
        "count",
        "max_bytes",
        "max_rows",
        "max_items",
        "max_messages",
        "capacity",
        "limit",
        "size",
        "ceiling",
    }
)
LIMITS_ENTRY_ID_RE = re.compile(r"^[a-z][a-z0-9_]*\Z")
_LIMITS_FIXED_BYTE_OR_COUNT_RE = re.compile(
    r"^\s*\d+(?:[_,]\d+)*(?:\.\d+)?\s*"
    r"(?:[KMGT]i?B|B|bytes?|rows?|items?|entries|elements?|records?|frames?|points?|nodes?|messages?|views?|steps?)?\s*\Z",
    re.IGNORECASE,
)
LIMITS_CLASS_SECTIONS: tuple[tuple[str, str, str], ...] = (
    (
        "memory_budget",
        "Memory Budgets",
        (
            "Memory budgets derive their byte targets from physical RAM "
            "or GPU memory with no fixed ceiling."
        ),
    ),
    (
        "result_cap",
        "Streaming and Paging",
        (
            "Large queries, scenes, and streams use cursor paging, chunked parts, "
            "retained rings, or backpressure instead of a fixed result cap."
        ),
    ),
    (
        "wait",
        "Progress Watchdogs and Waits",
        (
            "Waits and silence watchdogs bound stalled peers, reconnect backoff, "
            "and frame cadence without a fixed ceiling on active work."
        ),
    ),
    (
        "input_safety",
        "Input Safety Limits",
        (
            "Input safety bounds reject malformed files, oversized frames, "
            "and abusive requests before they allocate excessive memory."
        ),
    ),
    (
        "tuning",
        "Tuning Constants",
        (
            "Tuning constants record measured thresholds and capacities "
            "for graphics, layout, and transport code."
        ),
    ),
)


@dataclass(frozen=True)
class FullTarget:
    """Generated file owned completely by a registry file."""

    rel: str
    render: Callable[[dict[str, Any]], str]


@dataclass(frozen=True)
class BlockTarget:
    """Generated section inside a hand-maintained file bounded by markers."""

    rel: str
    begin: str
    end: str
    render: Callable[[dict[str, Any]], str]


@dataclass(frozen=True)
class RegistryHandler:
    """Validation, generation, and copy-checking hooks for one registry file."""

    name: str
    validate: Callable[[dict[str, Any]], None]
    full_targets: tuple[FullTarget, ...] = ()
    block_targets: tuple[BlockTarget, ...] = ()
    check_copies: Callable[[pathlib.Path, dict[str, Any]], list[str]] | None = None
    validate_paths: Callable[[pathlib.Path, dict[str, Any]], None] | None = None
    # Adds the other registry files that this registry file refers to.
    attach: Callable[[pathlib.Path, dict[str, Any]], dict[str, Any]] | None = None


def gen_banner(name: str) -> str:
    """Return the generated-file banner string for a registry name."""
    return f"Generated by tools/registry/registry.py from {REGISTRY_DIR_REL}/{name}.toml; do not edit by hand."


def _replace_marked_block(existing: str, begin: str, end: str, body: str, rel: str) -> str:
    """Replace the text between begin + '\\n' and end in a managed file."""
    begin_count = existing.count(begin)
    end_count = existing.count(end)
    if begin_count == 0 or end_count == 0:
        raise ValueError(f"{rel} is missing markers {begin!r} ... {end!r}")
    if begin_count > 1 or end_count > 1:
        raise ValueError(f"{rel} has duplicated markers {begin!r} ... {end!r}")

    begin_idx = existing.index(begin)
    end_idx = existing.index(end)
    if end_idx < begin_idx:
        raise ValueError(f"{rel} has markers out of order {begin!r} ... {end!r}")

    after_begin = begin_idx + len(begin)
    if after_begin >= len(existing) or existing[after_begin] != "\n" or end_idx < after_begin + 1:
        raise ValueError(f"{rel} requires a newline after {begin!r} before {end!r}")

    return existing[: after_begin + 1] + body + existing[end_idx:]


def _validate_relative_path(ctx: str, value: Any) -> str:
    if not isinstance(value, str) or not value.strip() or value != value.strip():
        raise ValueError(f"{ctx} must be a non-empty relative path string")
    if "\x00" in value:
        raise ValueError(f"{ctx} must not contain NUL bytes")
    posix = pathlib.PurePosixPath(value)
    win = pathlib.PureWindowsPath(value)
    if (
        posix.is_absolute()
        or win.is_absolute()
        or bool(win.drive)
        or pathlib.Path(value).is_absolute()
    ):
        raise ValueError(f"{ctx} must be a relative path, got {value!r}")
    if ".." in posix.parts or ".." in win.parts:
        raise ValueError(f"{ctx} must not contain '..' segments, got {value!r}")
    if not posix.parts or posix.parts == (".",):
        raise ValueError(f"{ctx} must name a file inside the repository, got {value!r}")
    return value


def validate_schema_version(reg_name: str, data: dict[str, Any]) -> None:
    """Verify that schema_version equals integer 1."""
    sv = data.get("schema_version")
    if type(sv) is not int or sv != 1:
        raise ValueError(
            f"{REGISTRY_DIR_REL}/{reg_name}.toml: schema_version must be integer 1, got {sv!r}"
        )


def validate_common_entry(
    reg_name: str,
    entry_id: str,
    entry: Any,
    *,
    allow_value_groups: bool = True,
    section: str = "entries",
) -> None:
    """Validate the four required common fields on a registry entry."""
    if not isinstance(entry_id, str) or not entry_id.strip():
        raise ValueError(f"{REGISTRY_DIR_REL}/{reg_name}.toml: entry id must be a non-empty string")
    ctx = f"{REGISTRY_DIR_REL}/{reg_name}.toml: [{section}.{entry_id}]"
    if not isinstance(entry, dict):
        raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

    summary = entry.get("summary")
    if not isinstance(summary, str) or not summary.strip():
        raise ValueError(f"{ctx}.summary must be a non-empty string")

    source = entry.get("source")
    if not isinstance(source, str) or not source.strip():
        raise ValueError(f"{ctx}.source must be a non-empty string")

    status = entry.get("status")
    if not isinstance(status, str) or status not in VALID_STATUSES:
        raise ValueError(f"{ctx}.status must be 'active' or 'retired', got {status!r}")

    if status == "retired":
        replaced_by = entry.get("replaced_by")
        if not isinstance(replaced_by, str) or not replaced_by.strip():
            raise ValueError(
                f"{ctx}.replaced_by must be a non-empty string when status is 'retired'"
            )
    elif "replaced_by" in entry:
        raise ValueError(f"{ctx}.replaced_by must not be present when status is 'active'")

    if "copies" not in entry or not isinstance(entry["copies"], list):
        raise ValueError(f"{ctx}.copies must be a list of {{file, pattern}} tables")

    for idx, copy_spec in enumerate(entry["copies"]):
        copy_ctx = f"{ctx}.copies[{idx}]"
        if not isinstance(copy_spec, dict):
            raise ValueError(f"{copy_ctx} must be a table")  # noqa: TRY004
        if set(copy_spec.keys()) != COPY_SPEC_KEYS:
            raise ValueError(
                f"{copy_ctx} must have exact keys 'file' and 'pattern', "
                f"got {sorted(copy_spec.keys())!r}"
            )
        _validate_relative_path(f"{copy_ctx}.file", copy_spec["file"])

        pattern = copy_spec["pattern"]
        if not isinstance(pattern, str) or not pattern.strip():
            raise ValueError(f"{copy_ctx}.pattern must be a non-empty string")
        try:
            rx = re.compile(pattern, re.MULTILINE)
        except re.error as exc:
            raise ValueError(f"{copy_ctx}.pattern is not a valid regex: {exc}") from exc

        if not allow_value_groups:
            if rx.groups > 0:
                raise ValueError(
                    f"{copy_ctx}.pattern must not define capturing groups"
                )
        elif rx.groupindex:
            unknown = sorted(set(rx.groupindex) - ALLOWED_CAPTURE_GROUPS)
            if unknown:
                raise ValueError(
                    f"{copy_ctx}.pattern uses unsupported named capture group(s): "
                    f"{', '.join(unknown)}"
                )
            if rx.groups > len(rx.groupindex):
                raise ValueError(
                    f"{copy_ctx}.pattern mixes named and unnamed capture groups"
                )
        elif rx.groups > 1:
            raise ValueError(
                f"{copy_ctx}.pattern has {rx.groups} unnamed capture groups; at most 1 is allowed"
            )


def validate_copy_value_parts(
    reg_name: str,
    entry_id: str,
    copies: list[dict[str, Any]],
    expected_value: str | float | None = None,
    *,
    section: str = "entries",
) -> None:
    """Verify that minor/patch capture groups have matching dot-separated parts."""
    val_str = str(expected_value) if expected_value is not None else entry_id
    parts = val_str.split(".")
    for idx, copy_spec in enumerate(copies):
        rx = re.compile(copy_spec["pattern"], re.MULTILINE)
        if "minor" in rx.groupindex and (len(parts) < 2 or not parts[1]):
            raise ValueError(
                f"{REGISTRY_DIR_REL}/{reg_name}.toml: [{section}.{entry_id}].copies[{idx}] "
                f"uses (?P<minor>...) but value {val_str!r} has fewer than 2 dot-separated parts"
            )
        if "patch" in rx.groupindex and (len(parts) < 3 or not parts[2]):
            raise ValueError(
                f"{REGISTRY_DIR_REL}/{reg_name}.toml: [{section}.{entry_id}].copies[{idx}] "
                f"uses (?P<patch>...) but value {val_str!r} has fewer than 3 dot-separated parts"
            )


def check_entry_copies(
    root: pathlib.Path,
    reg_name: str,
    entry_id: str,
    entry: dict[str, Any],
    expected_value: str | float | None = None,
    *,
    section: str = "entries",
) -> list[str]:
    """Verify every {file, pattern} copy listed on a registry entry."""
    issues: list[str] = []
    val_str = str(expected_value) if expected_value is not None else entry_id
    parts = val_str.split(".")
    reg_rel = f"{REGISTRY_DIR_REL}/{reg_name}.toml"

    for copy_spec in entry["copies"]:
        file_rel = copy_spec["file"]
        pattern = copy_spec["pattern"]
        rx = re.compile(pattern, re.MULTILINE)
        if "minor" in rx.groupindex and (len(parts) < 2 or not parts[1]):
            raise ValueError(
                f"{reg_rel}: [{section}.{entry_id}] copy pattern for {file_rel!r} "
                f"uses (?P<minor>...) but value {val_str!r} has fewer than 2 dot-separated parts"
            )
        if "patch" in rx.groupindex and (len(parts) < 3 or not parts[2]):
            raise ValueError(
                f"{reg_rel}: [{section}.{entry_id}] copy pattern for {file_rel!r} "
                f"uses (?P<patch>...) but value {val_str!r} has fewer than 3 dot-separated parts"
            )

        path = root / file_rel
        if not path.is_file():
            issues.append(f"{file_rel}: file is missing (copy of {entry_id} in {reg_rel})")
            continue

        text = path.read_text(encoding="utf-8")
        matches = list(rx.finditer(text))
        if not matches:
            issues.append(f"{file_rel}: copy pattern {pattern!r} for {entry_id} did not match")
            continue

        for match in matches:
            if rx.groupindex:
                for gname in rx.groupindex:
                    if gname == "value":
                        want = val_str
                    elif gname == "major":
                        want = parts[0]
                    elif gname == "minor":
                        want = parts[1]
                    elif gname == "patch":
                        want = parts[2]
                    else:
                        raise ValueError(
                            f"{reg_rel}: [{section}.{entry_id}] unknown capture group {gname!r}"
                        )
                    actual = match.group(gname)
                    if actual != want:
                        issues.append(
                            f"{file_rel}: {entry_id} ({gname}) is {actual!r}, "
                            f"expected {want!r} from {reg_rel}"
                        )
            elif rx.groups == 1:
                actual = match.group(1)
                if actual != val_str:
                    issues.append(
                        f"{file_rel}: {entry_id} is {actual!r}, "
                        f"expected {val_str!r} from {reg_rel}"
                    )

    return issues


# ---------------------------------------------------------------------------
# Versions registry
# ---------------------------------------------------------------------------


def validate_versions(data: dict[str, Any]) -> None:
    """Validate registry/versions.toml."""
    validate_schema_version("versions", data)
    entries = data.get("entries")
    if not isinstance(entries, dict) or not entries:
        raise ValueError(f"{REGISTRY_DIR_REL}/versions.toml: [entries] must be a non-empty table")

    for entry_id, entry in entries.items():
        ctx = f"{REGISTRY_DIR_REL}/versions.toml: [entries.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - VERSIONS_ENTRY_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        title = entry.get("title")
        if not isinstance(title, str) or not title.strip():
            raise ValueError(f"{ctx}.title must be a non-empty string")

        value = entry.get("value")
        if type(value) is not int and not (isinstance(value, str) and bool(value.strip())):
            raise ValueError(f"{ctx}.value must be an integer or a non-empty string")

        validate_common_entry("versions", entry_id, entry)
        validate_copy_value_parts("versions", entry_id, entry["copies"], value)


def render_versions_table(data: dict[str, Any]) -> str:
    """Render the generated Markdown versions table for compatibility-and-epochs.md."""
    lines = [
        f"<!-- {gen_banner('versions')} -->",
        "| Surface | Current Value | Status | Summary |",
        "|---|---|---|---|",
    ]
    for entry in data["entries"].values():
        title = md_cell(entry["title"])
        value = md_code(str(entry["value"]))
        if entry["status"] == "active":
            status_text = "Active"
        else:
            status_text = f"Retired (replaced by {md_code(entry['replaced_by'])})"
        summary = md_cell(entry["summary"])
        lines.append(f"| {title} | {value} | {status_text} | {summary} |")
    return "\n".join(lines) + "\n"


def check_versions_copies(root: pathlib.Path, data: dict[str, Any]) -> list[str]:
    """Check all code copies declared in registry/versions.toml."""
    issues: list[str] = []
    for entry_id, entry in data["entries"].items():
        issues.extend(
            check_entry_copies(root, "versions", entry_id, entry, expected_value=entry["value"])
        )
    return issues


# ---------------------------------------------------------------------------
# Environment registry
# ---------------------------------------------------------------------------


def env_block_markers(area: str) -> tuple[str, str]:
    """Return the (begin, end) marker comments for an environment doc section."""
    return (f"<!-- BEGIN generated env {area} -->", f"<!-- END generated env {area} -->")


def validate_env(data: dict[str, Any]) -> None:
    """Validate registry/env.toml."""
    validate_schema_version("env", data)
    reg_rel = f"{REGISTRY_DIR_REL}/env.toml"
    unknown_top = sorted(set(data.keys()) - ENV_TOP_LEVEL_KEYS)
    if unknown_top:
        raise ValueError(f"{reg_rel}: unknown top-level key(s): {', '.join(unknown_top)}")

    false_positives: dict[str, str] = {}
    if "false_positives" in data:
        raw_fp = data["false_positives"]
        if not isinstance(raw_fp, dict):
            raise ValueError(f"{reg_rel}: [false_positives] must be a table")
        for fp_key, reason in raw_fp.items():
            if not isinstance(fp_key, str) or not ENV_FALSE_POSITIVE_KEY_RE.fullmatch(fp_key):
                raise ValueError(
                    f"{reg_rel}: [false_positives] key {fp_key!r} must match ^CALIPER_[A-Z0-9_]*$"
                )
            if not isinstance(reason, str) or not reason.strip():
                raise ValueError(
                    f"{reg_rel}: [false_positives.{fp_key}] reason must be a non-empty string"
                )
            false_positives[fp_key] = reason

    entries = data.get("entries")
    if not isinstance(entries, dict) or not entries:
        raise ValueError(f"{reg_rel}: [entries] must be a non-empty table")

    seen_cpp_names: dict[str, str] = {}
    for var_name, entry in entries.items():
        if not isinstance(var_name, str) or not ENV_VAR_NAME_RE.fullmatch(var_name):
            raise ValueError(
                f"{reg_rel}: entry key {var_name!r} must match ^CALIPER_[A-Z0-9_]+$"
            )
        if var_name in false_positives:
            raise ValueError(
                f"{reg_rel}: {var_name!r} cannot appear in both [entries] and [false_positives]"
            )
        ctx = f"{reg_rel}: [entries.{var_name}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - ENV_ENTRY_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        var_type = entry.get("type")
        if not isinstance(var_type, str) or var_type not in ENV_TYPES:
            allowed_types = ", ".join(sorted(ENV_TYPES))
            raise ValueError(f"{ctx}.type must be one of {allowed_types}, got {var_type!r}")

        default = entry.get("default")
        if not isinstance(default, str):
            raise ValueError(f"{ctx}.default must be a string, got {default!r}")  # noqa: TRY004

        area = entry.get("area")
        if not isinstance(area, str) or area not in ENV_AREAS:
            allowed_areas = ", ".join(ENV_AREAS)
            raise ValueError(f"{ctx}.area must be one of {allowed_areas}, got {area!r}")

        # Only names that standalone tools use need a binding outside the product libraries.
        bindings = entry.get("bindings", [])
        if not isinstance(bindings, list) or any(item not in ("cmake", "python", "shell", "web") for item in bindings):
            raise ValueError(f"{ctx}.bindings must be a list of supported tool bindings")

        if "config" in entry:
            config = entry["config"]
            if not isinstance(config, str) or not config.strip():
                raise ValueError(f"{ctx}.config must be a non-empty string when present")

        validate_common_entry("env", var_name, entry)
        if entry["status"] == "active" and not entry["copies"]:
            raise ValueError(f"{ctx}.copies must be non-empty when status is 'active'")
        if entry["status"] == "active":
            if var_name == "ENV_VARS":
                raise ValueError(
                    f"{ctx}: name {var_name!r} collides with a reserved generated constant"
                )
            cpp_name = env_cpp_const_name(var_name)
            if cpp_name == "k":
                raise ValueError(
                    f"{ctx}: cannot derive a C++ constant name from {var_name!r}"
                )
            if cpp_name in seen_cpp_names:
                raise ValueError(
                    f"{ctx}: C++ constant name {cpp_name!r} collides with "
                    f"{seen_cpp_names[cpp_name]!r}"
                )
            seen_cpp_names[cpp_name] = var_name
        validate_copy_value_parts("env", var_name, entry["copies"], expected_value=var_name)


def render_env_table(data: dict[str, Any], area: str) -> str:
    """Render one generated Markdown environment-variable table for an area."""
    lines = [
        f"<!-- {gen_banner('env')} -->",
        "| Variable | Type | Default | Summary |",
        "|---|---|---|---|",
    ]
    for var_name, entry in data["entries"].items():
        if entry["area"] != area:
            continue
        var_col = md_code(var_name)
        type_col = md_code(entry["type"])
        default_col = "Unset" if entry["default"] == "" else md_code(entry["default"])
        summary = md_cell(entry["summary"])
        if entry["status"] == "retired":
            summary = f"Retired (replaced by {md_code(entry['replaced_by'])}). {summary}"
        if "config" in entry:
            if not summary.endswith((".", "!", "?")):
                summary = f"{summary}."
            summary = f"{summary} Settings file: {md_code(entry['config'])}."
        lines.append(f"| {var_col} | {type_col} | {default_col} | {summary} |")
    return "\n".join(lines) + "\n"


def _make_env_block_targets() -> tuple[BlockTarget, ...]:
    targets: list[BlockTarget] = []
    for area in ENV_AREAS:
        begin, end = env_block_markers(area)
        targets.append(
            BlockTarget(
                rel=ENV_DOC_REL,
                begin=begin,
                end=end,
                render=lambda data, _area=area: render_env_table(data, _area),
            )
        )
    return tuple(targets)


def _extract_python_strings(source: bytes, rel_file: str) -> list[str]:
    """Extract all non-docstring string constants from a Python source file."""
    try:
        tree = ast.parse(source, filename=rel_file)
    except SyntaxError as exc:
        raise ValueError(f"{rel_file}: invalid Python syntax: {exc}") from exc

    docstring_ids: set[int] = set()
    for node in ast.walk(tree):
        if (
            isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef))
            and node.body
            and isinstance(node.body[0], ast.Expr)
            and isinstance(node.body[0].value, ast.Constant)
            and isinstance(node.body[0].value.value, str)
        ):
            docstring_ids.add(id(node.body[0].value))

    strings: list[str] = []
    for node in ast.walk(tree):
        if (
            isinstance(node, ast.Constant)
            and isinstance(node.value, str)
            and id(node) not in docstring_ids
        ):
            strings.append(node.value)
    return strings


def _decode_clike_escape(text: str, pos: int, length: int) -> tuple[str, int]:
    """Decode one backslash escape starting at pos in a C/C++/JS/TS string literal."""
    if pos + 1 >= length:
        return "", length
    nxt = text[pos + 1]
    if nxt == "\n":
        return "", pos + 2
    if nxt == "\r" and pos + 2 < length and text[pos + 2] == "\n":
        return "", pos + 3
    mapped = _SIMPLE_ESCAPES.get(nxt)
    if mapped is not None:
        return mapped, pos + 2
    if nxt in _OCT_DIGITS:
        end = pos + 2
        while end < length and end < pos + 4 and text[end] in _OCT_DIGITS:
            end += 1
        return chr(int(text[pos + 1 : end], 8)), end
    if nxt == "x" and pos + 3 < length:
        hex_part = text[pos + 2 : pos + 4]
        if all(ch in _HEX_DIGITS for ch in hex_part):
            return chr(int(hex_part, 16)), pos + 4
    if nxt == "u":
        if pos + 3 < length and text[pos + 2] == "{":
            close = text.find("}", pos + 3)
            if close != -1 and close > pos + 3:
                hex_part = text[pos + 3 : close]
                if all(ch in _HEX_DIGITS for ch in hex_part):
                    codepoint = int(hex_part, 16)
                    if codepoint <= 0x10FFFF:
                        return chr(codepoint), close + 1
        if pos + 5 < length:
            hex_part = text[pos + 2 : pos + 6]
            if all(ch in _HEX_DIGITS for ch in hex_part):
                return chr(int(hex_part, 16)), pos + 6
    if nxt == "U" and pos + 9 < length:
        hex_part = text[pos + 2 : pos + 10]
        if all(ch in _HEX_DIGITS for ch in hex_part):
            codepoint = int(hex_part, 16)
            if codepoint <= 0x10FFFF:
                return chr(codepoint), pos + 10
    return nxt, pos + 2


def _extract_clike_strings_and_code(
    text: str,
    *,
    is_js_ts: bool,
    preserve_quoted_strings: bool = False,
) -> tuple[list[str], str]:
    """Extract string literals and non-comment/non-string code from C/C++/ObjC++/JS/TS."""
    strings: list[str] = []
    code_parts: list[str] = []
    i = 0
    n = len(text)
    template_depths: list[int] = []
    can_regex = True

    def scan_template_part(pos: int) -> tuple[int, bool]:
        buf: list[str] = []
        while pos < n:
            ch = text[pos]
            if ch == "\\":
                decoded, pos = _decode_clike_escape(text, pos, n)
                buf.append(decoded)
                continue
            if ch == "`":
                strings.append("".join(buf))
                return pos + 1, False
            if ch == "$" and pos + 1 < n and text[pos + 1] == "{":
                strings.append("".join(buf))
                template_depths.append(0)
                return pos + 2, True
            buf.append(ch)
            pos += 1
        strings.append("".join(buf))
        return pos, False

    while i < n:
        ch = text[i]
        if ch == "/" and i + 1 < n:
            nxt = text[i + 1]
            if nxt == "/":
                j = i + 2
                while j < n:
                    nl = text.find("\n", j)
                    if nl == -1:
                        j = n
                        break
                    if not is_js_ts and (
                        (nl > j and text[nl - 1] == "\\")
                        or (nl > j + 1 and text[nl - 1] == "\r" and text[nl - 2] == "\\")
                    ):
                        j = nl + 1
                        continue
                    j = nl + 1
                    break
                i = j
                if is_js_ts:
                    code_parts.append("\n")
                continue
            if nxt == "*":
                end = text.find("*/", i + 2)
                i = n if end == -1 else end + 2
                if is_js_ts:
                    code_parts.append(" ")
                continue
            if is_js_ts and can_regex:
                j = i + 1
                in_char_class = False
                closed = False
                while j < n:
                    rc = text[j]
                    if rc == "\\":
                        j += 2
                        continue
                    if rc == "\n":
                        break
                    if rc == "[":
                        in_char_class = True
                    elif rc == "]":
                        in_char_class = False
                    elif rc == "/" and not in_char_class:
                        j += 1
                        while j < n and text[j].isalpha():
                            j += 1
                        closed = True
                        break
                    j += 1
                if closed:
                    i = j
                    code_parts.append(" ")
                    can_regex = False
                    continue

        if ch in ('"', "'"):
            quote = ch
            start = i
            i += 1
            buf: list[str] = []
            while i < n:
                sc = text[i]
                if sc == "\\":
                    decoded, i = _decode_clike_escape(text, i, n)
                    buf.append(decoded)
                    continue
                if sc == quote:
                    i += 1
                    break
                if sc == "\n":
                    break
                buf.append(sc)
                i += 1
            strings.append("".join(buf))
            if is_js_ts:
                code_parts.append(text[start:i] if preserve_quoted_strings else " ")
                can_regex = False
            continue

        if is_js_ts and ch == "`":
            i, entered_expr = scan_template_part(i + 1)
            code_parts.append(" ")
            can_regex = entered_expr
            continue

        if is_js_ts and template_depths:
            if ch == "{":
                template_depths[-1] += 1
                code_parts.append(ch)
                can_regex = True
                i += 1
                continue
            if ch == "}":
                if template_depths[-1] == 0:
                    template_depths.pop()
                    code_parts.append(" ")
                    i, entered_expr = scan_template_part(i + 1)
                    can_regex = entered_expr
                    continue
                template_depths[-1] -= 1
                code_parts.append(ch)
                can_regex = False
                i += 1
                continue

        if ch.isalpha() or ch == "_" or (is_js_ts and ch == "$"):
            if not is_js_ts:
                raw_match = _CPP_RAW_STRING_RE.match(text, i)
                if raw_match is not None:
                    delim = raw_match.group(1)
                    closing = f'){delim}"'
                    end = text.find(closing, raw_match.end())
                    if end == -1:
                        strings.append(text[raw_match.end() :])
                        i = n
                    else:
                        strings.append(text[raw_match.end() : end])
                        i = end + len(closing)
                    continue
            j = i + 1
            while j < n and (
                text[j].isalnum() or text[j] == "_" or (is_js_ts and text[j] == "$")
            ):
                j += 1
            ident = text[i:j]
            if is_js_ts:
                code_parts.append(ident)
                can_regex = ident in _JS_REGEX_KEYWORDS
            i = j
            continue

        if ch.isdigit():
            j = i + 1
            if not is_js_ts:
                while j < n and (text[j].isalnum() or text[j] in "_'"):
                    j += 1
            else:
                while j < n and (text[j].isalnum() or text[j] == "_"):
                    j += 1
                code_parts.append(text[i:j])
                can_regex = False
            i = j
            continue

        if is_js_ts and ch in "+-" and i + 1 < n and text[i + 1] == ch:
            code_parts.append(ch * 2)
            can_regex = False
            i += 2
            continue

        if is_js_ts:
            code_parts.append(ch)
            if not ch.isspace():
                can_regex = ch not in ")]"
        i += 1

    return strings, "".join(code_parts)


def _iter_env_scan_files(root: pathlib.Path) -> list[tuple[pathlib.Path, str]]:
    """Yield sorted (path, rel_posix) pairs under ENV_SCAN_DIRS."""
    scanned: list[tuple[pathlib.Path, str]] = []
    for scan_dir_rel in ENV_SCAN_DIRS:
        scan_dir = root / scan_dir_rel
        if not scan_dir.is_dir():
            continue
        for dirpath, dirs, files in os.walk(scan_dir):
            dir_path = pathlib.Path(dirpath)
            rel_dir = dir_path.relative_to(root)
            dirs[:] = sorted(
                d
                for d in dirs
                if d not in ENV_SKIP_DIR_PARTS
                and (rel_dir / d).parts[:4] != ("sdk", "python", "caliper", "_web")
            )
            for fname in sorted(files):
                if fname.endswith(".inc"):
                    continue
                path = dir_path / fname
                if path.suffix not in ENV_SCAN_SUFFIXES or not path.is_file():
                    continue
                rel_path = path.relative_to(root)
                if any(part in ENV_SKIP_DIR_PARTS for part in rel_path.parts):
                    continue
                if rel_path.parts[:4] == ("sdk", "python", "caliper", "_web"):
                    continue
                rel_file = rel_path.as_posix()
                if rel_file in ENV_SKIP_REL_FILES:
                    continue
                scanned.append((path, rel_file))
    return scanned


def _scan_env_literals(root: pathlib.Path) -> list[tuple[str, list[str]]]:
    """Scan ENV_SCAN_DIRS and return (rel_file, sorted CALIPER_ tokens) pairs."""
    results: list[tuple[str, list[str]]] = []
    for path, rel_file in _iter_env_scan_files(root):
        tokens: set[str] = set()
        if path.suffix == ".py":
            for literal in _extract_python_strings(path.read_bytes(), rel_file):
                tokens.update(ENV_LITERAL_TOKEN_RE.findall(literal))
        else:
            is_js_ts = path.suffix in ENV_JS_TS_SUFFIXES
            text = path.read_text(encoding="utf-8", errors="replace")
            literals, code = _extract_clike_strings_and_code(text, is_js_ts=is_js_ts)
            for literal in literals:
                tokens.update(ENV_LITERAL_TOKEN_RE.findall(literal))
            if is_js_ts:
                tokens.update(ENV_JS_PROCESS_ENV_RE.findall(code))

        if tokens:
            results.append((rel_file, sorted(tokens)))
    return results


def check_env(root: pathlib.Path, data: dict[str, Any]) -> list[str]:
    """Check declared copies and scan source files for unregistered CALIPER_ literals."""
    issues: list[str] = []
    entries = data["entries"]
    false_positives = data.get("false_positives", {})

    for var_name, entry in entries.items():
        issues.extend(
            check_entry_copies(root, "env", var_name, entry, expected_value=var_name)
        )

    reported_false_positives: list[tuple[str, str]] = []
    for rel_file, tokens in _scan_env_literals(root):
        for tok in tokens:
            if tok in entries:
                continue
            if tok in false_positives:
                reported_false_positives.append((tok, rel_file))
            else:
                issues.append(
                    f"{rel_file}: unregistered CALIPER_ literal {tok!r} "
                    f"(add an entry or false_positives reason in {REGISTRY_DIR_REL}/env.toml)"
                )

    if reported_false_positives:
        unique_fp = {tok for tok, _ in reported_false_positives}
        print(
            f"env: reported {len(unique_fp)} allow-listed non-variable literal(s): "
            f"{', '.join(sorted(unique_fp))}",
            file=sys.stdout,
        )

    return issues


# ---------------------------------------------------------------------------
# Names registry
# ---------------------------------------------------------------------------


def snake_to_pascal(entry_id: str) -> str:
    """Convert a lower_snake_case registry entry id to PascalCase."""
    return "".join(part.capitalize() for part in entry_id.split("_") if part)


def _cpp_string_literal(text: str) -> str:
    """Encode text as a C++17 double-quoted string literal."""
    out: list[str] = ['"']
    for ch in text:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 0x20 or ord(ch) == 0x7F:
            out.append(f"\\{ord(ch):03o}")
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def _py_ts_string_literal(text: str) -> str:
    """Encode text as a double-quoted Python and TypeScript string literal."""
    return (
        json.dumps(text, ensure_ascii=False)
        .replace("\u2028", "\\u2028")
        .replace("\u2029", "\\u2029")
    )


def _py_str_tuple(items: list[str]) -> str:
    """Render a list of strings as a Python tuple literal."""
    if not items:
        return "()"
    if len(items) == 1:
        return f"({_py_ts_string_literal(items[0])},)"
    return "(" + ", ".join(_py_ts_string_literal(item) for item in items) + ")"


def _validate_names_section_table(reg_rel: str, data: dict[str, Any], section: str) -> dict[str, Any]:
    table = data.get(section)
    if not isinstance(table, dict) or not table:
        raise ValueError(f"{reg_rel}: [{section}] must be a non-empty table")
    return table


def _validate_names_entry_id(reg_rel: str, section: str, entry_id: Any) -> str:
    if not isinstance(entry_id, str) or not NAMES_ENTRY_ID_RE.fullmatch(entry_id):
        raise ValueError(
            f"{reg_rel}: [{section}] entry id {entry_id!r} must match ^[a-z][a-z0-9_]*$"
        )
    return entry_id


def dependabot_pair(data: dict[str, Any]) -> tuple[bytes, bytes] | None:
    """Return the Git address parts. Older registries do not identify Dependabot."""
    if "dependabot" not in data:
        return None
    row = data["dependabot"]
    if not (isinstance(row, dict) and row.keys() == {"local", "domain"}
            and all(isinstance(part, str) and re.fullmatch(r"[^\s@<>]+", part) for part in row.values())):
        raise ValueError(f"{NAMES_REGISTRY_REL}: invalid Dependabot local part or domain")
    return row["local"].encode(), row["domain"].encode()


def validate_names(data: dict[str, Any]) -> None:
    """Validate registry/names.toml."""
    validate_schema_version("names", data)
    reg_rel = f"{REGISTRY_DIR_REL}/names.toml"

    unknown_top = sorted(set(data.keys()) - NAMES_TOP_LEVEL_KEYS)
    if unknown_top:
        raise ValueError(f"{reg_rel}: unknown top-level key(s): {', '.join(unknown_top)}")
    missing_top = sorted(NAMES_REQUIRED_TOP_LEVEL_KEYS - set(data.keys()))
    if missing_top:
        raise ValueError(f"{reg_rel}: missing required top-level key(s): {', '.join(missing_top)}")

    dependabot_pair(data)
    products = _validate_names_section_table(reg_rel, data, "products")
    seen_product_pascal: set[str] = set()
    for raw_id, entry in products.items():
        entry_id = _validate_names_entry_id(reg_rel, "products", raw_id)
        ctx = f"{reg_rel}: [products.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - NAMES_PRODUCT_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        pascal = snake_to_pascal(entry_id)
        if pascal in seen_product_pascal:
            raise ValueError(
                f"{ctx}: PascalCase name {pascal!r} collides with another [products] entry"
            )
        seen_product_pascal.add(pascal)

        title = entry.get("title")
        if not isinstance(title, str) or not title.strip():
            raise ValueError(f"{ctx}.title must be a non-empty string")

        code_names = entry.get("code_names")
        if not isinstance(code_names, list):
            raise ValueError(f"{ctx}.code_names must be a list of non-empty strings")  # noqa: TRY004
        for idx, item in enumerate(code_names):
            if not isinstance(item, str) or not item.strip():
                raise ValueError(f"{ctx}.code_names[{idx}] must be a non-empty string")

        if "glossary" in entry:
            glossary = entry["glossary"]
            if not isinstance(glossary, str) or not glossary.strip():
                raise ValueError(f"{ctx}.glossary must be a non-empty string when present")

        if entry.get("status") != "active":
            raise ValueError(f"{ctx}.status must be 'active', got {entry.get('status')!r}")
        validate_common_entry("names", entry_id, entry, section="products")

        expected_value = code_names[0] if code_names else title
        validate_copy_value_parts(
            "names", entry_id, entry["copies"], expected_value=expected_value, section="products"
        )

    validate_names_interfaces(data)

    kinds = _validate_names_section_table(reg_rel, data, "kinds")
    for raw_id, entry in kinds.items():
        entry_id = _validate_names_entry_id(reg_rel, "kinds", raw_id)
        ctx = f"{reg_rel}: [kinds.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - NAMES_KIND_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        title = entry.get("title")
        if not isinstance(title, str) or not title.strip():
            raise ValueError(f"{ctx}.title must be a non-empty string")

        separator = entry.get("separator")
        if not isinstance(separator, str) or not separator.strip():
            raise ValueError(f"{ctx}.separator must be a non-empty string")

        pattern = entry.get("pattern")
        if not isinstance(pattern, str) or not pattern.strip():
            raise ValueError(f"{ctx}.pattern must be a non-empty string")
        try:
            kind_rx = re.compile(pattern)
        except re.error as exc:
            raise ValueError(f"{ctx}.pattern is not a valid regex: {exc}") from exc

        examples = entry.get("examples")
        if not isinstance(examples, list) or not examples:
            raise ValueError(f"{ctx}.examples must be a non-empty list of non-empty strings")
        for idx, example in enumerate(examples):
            if not isinstance(example, str) or not example.strip():
                raise ValueError(f"{ctx}.examples[{idx}] must be a non-empty string")
            if kind_rx.fullmatch(example) is None:
                raise ValueError(
                    f"{ctx}.examples[{idx}] ({example!r}) does not match pattern {pattern!r}"
                )

        if "allowed_exceptions" in entry:
            allowed_exceptions = entry["allowed_exceptions"]
            if not isinstance(allowed_exceptions, list):
                raise ValueError(
                    f"{ctx}.allowed_exceptions must be a list of unique non-empty strings"
                )
            seen_exceptions: set[str] = set()
            for idx, item in enumerate(allowed_exceptions):
                if not isinstance(item, str) or not item.strip() or item != item.strip():
                    raise ValueError(
                        f"{ctx}.allowed_exceptions[{idx}] must be a non-empty string"
                    )
                if item in seen_exceptions:
                    raise ValueError(
                        f"{ctx}.allowed_exceptions contains duplicate entry {item!r}"
                    )
                seen_exceptions.add(item)

        if entry.get("status") != "active":
            raise ValueError(f"{ctx}.status must be 'active', got {entry.get('status')!r}")
        validate_common_entry("names", entry_id, entry, section="kinds")
        validate_copy_value_parts(
            "names", entry_id, entry["copies"], expected_value=entry_id, section="kinds"
        )

    fixed = _validate_names_section_table(reg_rel, data, "fixed")
    seen_fixed_pascal: set[str] = set()
    for raw_id, entry in fixed.items():
        entry_id = _validate_names_entry_id(reg_rel, "fixed", raw_id)
        ctx = f"{reg_rel}: [fixed.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - NAMES_FIXED_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        upper_id = entry_id.upper()
        if upper_id in NAMES_PY_RESERVED_CONSTS:
            raise ValueError(
                f"{ctx}: uppercased id {upper_id!r} collides with a reserved generated constant"
            )

        pascal = snake_to_pascal(entry_id)
        if pascal in seen_fixed_pascal:
            raise ValueError(
                f"{ctx}: PascalCase name {pascal!r} collides with another [fixed] entry"
            )
        seen_fixed_pascal.add(pascal)

        category = entry.get("category")
        if not isinstance(category, str) or category not in NAMES_FIXED_CATEGORIES:
            allowed_cats = ", ".join(sorted(NAMES_FIXED_CATEGORIES))
            raise ValueError(f"{ctx}.category must be one of {allowed_cats}, got {category!r}")

        value = entry.get("value")
        if not isinstance(value, str) or not value.strip():
            raise ValueError(f"{ctx}.value must be a non-empty string")

        if entry.get("status") != "active":
            raise ValueError(f"{ctx}.status must be 'active', got {entry.get('status')!r}")
        validate_common_entry("names", entry_id, entry, section="fixed")
        if not entry["copies"]:
            raise ValueError(f"{ctx}.copies must be non-empty")
        validate_copy_value_parts(
            "names", entry_id, entry["copies"], expected_value=value, section="fixed"
        )

    terms = _validate_names_section_table(reg_rel, data, "terms")
    seen_terms: dict[str, str] = {}
    for raw_id, entry in terms.items():
        entry_id = _validate_names_entry_id(reg_rel, "terms", raw_id)
        ctx = f"{reg_rel}: [terms.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - NAMES_TERM_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        term = entry.get("term")
        if not isinstance(term, str) or not term.strip() or term != term.strip():
            raise ValueError(f"{ctx}.term must be a non-empty string with no outer spaces")
        # One concept has one name, so two entries cannot show the same term.
        key = _glossary_sort_key(term)
        if key in seen_terms:
            raise ValueError(f"{ctx}.term {term!r} repeats [terms.{seen_terms[key]}]")
        seen_terms[key] = entry_id

        # A word that is out of use moves to [retired] with its replacement, so a term is active.
        if entry.get("status") != "active":
            raise ValueError(f"{ctx}.status must be 'active', got {entry.get('status')!r}")
        validate_common_entry("names", entry_id, entry, section="terms")
        validate_copy_value_parts(
            "names", entry_id, entry["copies"], expected_value=term, section="terms"
        )

    retired = _validate_names_section_table(reg_rel, data, "retired")
    for raw_id, entry in retired.items():
        entry_id = _validate_names_entry_id(reg_rel, "retired", raw_id)
        ctx = f"{reg_rel}: [retired.{entry_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - NAMES_RETIRED_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        term = entry.get("term")
        if not isinstance(term, str) or not term.strip():
            raise ValueError(f"{ctx}.term must be a non-empty string")

        if "names" in entry:
            names = entry["names"]
            if not isinstance(names, list) or not names:
                raise ValueError(f"{ctx}.names must be a non-empty list of strings when present")
            for idx, name in enumerate(names):
                if not isinstance(name, str) or not name.strip() or name != name.strip():
                    raise ValueError(f"{ctx}.names[{idx}] must be a string with no outer spaces")
            if len(set(names)) != len(names):
                raise ValueError(f"{ctx}.names repeats a name")

        # renaming = true: the rename items still remove uses, and --check-retired fails only
        # when a count rises against the base. Without it, every use outside allowed_paths fails.
        if "renaming" in entry and type(entry["renaming"]) is not bool:
            raise ValueError(f"{ctx}.renaming must be a boolean, got {entry['renaming']!r}")

        retired_on = entry.get("retired_on")
        if not isinstance(retired_on, str) or not NAMES_DATE_RE.fullmatch(retired_on):
            raise ValueError(f"{ctx}.retired_on must match YYYY-MM-DD, got {retired_on!r}")
        try:
            datetime.date.fromisoformat(retired_on)
        except ValueError as exc:
            raise ValueError(
                f"{ctx}.retired_on is not a valid calendar date: {retired_on!r}"
            ) from exc

        case_sensitive = entry.get("case_sensitive")
        if type(case_sensitive) is not bool:
            raise ValueError(f"{ctx}.case_sensitive must be a boolean, got {case_sensitive!r}")

        # The files that keep the word by design, such as a test of the refusal of an old key.
        # An absent list means that no file keeps it.
        allowed_paths = entry.get("allowed_paths", [])
        if not isinstance(allowed_paths, list):
            raise ValueError(f"{ctx}.allowed_paths must be a list of relative path strings")  # noqa: TRY004
        for idx, rel_path in enumerate(allowed_paths):
            _validate_relative_path(f"{ctx}.allowed_paths[{idx}]", rel_path)
        if len(set(allowed_paths)) != len(allowed_paths):
            raise ValueError(f"{ctx}.allowed_paths repeats a path")

        if entry.get("status") != "retired":
            raise ValueError(f"{ctx}.status must be 'retired', got {entry.get('status')!r}")
        validate_common_entry("names", entry_id, entry, section="retired")
        validate_copy_value_parts(
            "names", entry_id, entry["copies"], expected_value=term, section="retired"
        )


def render_names_header(data: dict[str, Any]) -> str:
    """Render src/core/names_gen.h from registry/names.toml."""
    products: dict[str, Any] = data["products"]
    fixed: dict[str, Any] = data["fixed"]

    lines = [
        "// names_gen.h: canonical product names and shared naming constants.",
        f"// {gen_banner('names')}",
        "#pragma once",
        "",
        "#include <array>",
        "#include <string_view>",
        "",
        "namespace caliper_names {",
        "",
        "struct ProductSurface {",
        "  std::string_view id;",
        "  std::string_view title;",
        "  std::string_view code_name;",
        "};",
        "",
    ]

    product_rows: list[str] = []
    for entry_id, entry in products.items():
        pascal = snake_to_pascal(entry_id)
        title_lit = _cpp_string_literal(entry["title"])
        primary_code = entry["code_names"][0] if entry["code_names"] else ""
        code_lit = _cpp_string_literal(primary_code)
        title_const = f"kProduct{pascal}Title"
        code_const = f"kProduct{pascal}CodeName"
        lines.append(f"inline constexpr std::string_view {title_const} = {title_lit};")
        lines.append(f"inline constexpr std::string_view {code_const} = {code_lit};")
        product_rows.append(
            f"    {{{_cpp_string_literal(entry_id)}, {title_const}, {code_const}}},"
        )

    lines.append("")
    lines.append(f"inline constexpr std::array<ProductSurface, {len(products)}> kProducts = {{{{")
    lines.extend(product_rows)
    lines.append("}};")
    lines.append("")

    for entry_id, entry in fixed.items():
        pascal = snake_to_pascal(entry_id)
        val_lit = _cpp_string_literal(entry["value"])
        lines.append(f"inline constexpr std::string_view kFixed{pascal} = {val_lit};")

    lines.append("")
    lines.append("}  // namespace caliper_names")
    return "\n".join(lines) + "\n"


def render_names_python(data: dict[str, Any]) -> str:
    """Render sdk/python/caliper/_names_gen.py from registry/names.toml."""
    products: dict[str, Any] = data["products"]
    fixed: dict[str, Any] = data["fixed"]

    lines = [
        f'"""Canonical product names and shared naming constants. {gen_banner("names")}"""',
        "",
        "from __future__ import annotations",
        "",
        "PRODUCTS: dict[str, tuple[str, tuple[str, ...]]] = {",
    ]
    for entry_id, entry in products.items():
        key_lit = _py_ts_string_literal(entry_id)
        title_lit = _py_ts_string_literal(entry["title"])
        codes_lit = _py_str_tuple(entry["code_names"])
        lines.append(f"    {key_lit}: ({title_lit}, {codes_lit}),")
    lines.append("}")
    lines.append("")

    lines.append("PRODUCT_TITLES: dict[str, str] = {")
    for entry_id, entry in products.items():
        key_lit = _py_ts_string_literal(entry_id)
        title_lit = _py_ts_string_literal(entry["title"])
        lines.append(f"    {key_lit}: {title_lit},")
    lines.append("}")
    lines.append("")

    lines.append("FIXED: dict[str, str] = {")
    for entry_id, entry in fixed.items():
        key_lit = _py_ts_string_literal(entry_id)
        val_lit = _py_ts_string_literal(entry["value"])
        lines.append(f"    {key_lit}: {val_lit},")
    lines.append("}")
    lines.append("")

    for entry_id, entry in fixed.items():
        lines.append(f"{entry_id.upper()} = {_py_ts_string_literal(entry['value'])}")

    return "\n".join(lines) + "\n"


def render_names_ts(data: dict[str, Any]) -> str:
    """Render sdk/js/names.gen.ts from registry/names.toml."""
    products: dict[str, Any] = data["products"]
    fixed: dict[str, Any] = data["fixed"]

    lines = [
        "// TypeScript tables of product names and shared identifiers.",
        f"// {gen_banner('names')}",
        "",
        "export interface ProductSurface {",
        "  readonly title: string;",
        "  readonly codeNames: readonly string[];",
        "}",
        "",
        "export const PRODUCTS = {",
    ]
    for entry_id, entry in products.items():
        title_lit = _py_ts_string_literal(entry["title"])
        codes_lit = ", ".join(_py_ts_string_literal(code) for code in entry["code_names"])
        lines.append(f"  {entry_id}: {{ title: {title_lit}, codeNames: [{codes_lit}] }},")
    lines.append("} as const satisfies Readonly<Record<string, ProductSurface>>;")
    lines.append("")
    lines.append("export const FIXED = {")
    for entry_id, entry in fixed.items():
        val_lit = _py_ts_string_literal(entry["value"])
        lines.append(f"  {entry_id}: {val_lit},")
    lines.append("} as const satisfies Readonly<Record<string, string>>;")

    return "\n".join(lines) + "\n"


def _format_code_names_cell(code_names: list[str]) -> str:
    if not code_names:
        return "—"
    return ", ".join(md_code(code) for code in code_names)


def render_names_doc(data: dict[str, Any]) -> str:
    """Render docs/reference/naming.md from registry/names.toml."""
    lines = [
        f"<!-- {gen_banner('names')} -->",
        "# Naming",
        "",
        (
            "This reference defines the canonical names and identifier rules for Caliper. "
            "The source file `registry/names.toml` stores every name and rule. "
            "The script `tools/registry/registry.py` validates that file, checks code copies, "
            "and generates this page."
        ),
        "",
        "## Product Surfaces",
        "",
        (
            "Each Caliper surface uses one title in documentation and one or more tokens in code. "
            "Surfaces with no single token in code show a dash in the table below."
        ),
        "",
        "| Product | Code Name | Meaning |",
        "|---|---|---|",
    ]
    for entry in data["products"].values():
        product_col = md_cell(entry["title"])
        code_col = _format_code_names_cell(entry["code_names"])
        meaning_col = md_cell(entry["summary"])
        lines.append(f"| {product_col} | {code_col} | {meaning_col} |")

    lines.extend(
        [
            "",
            "## Identifier Rules",
            "",
            (
                "Identifiers follow one separator rule for each domain. "
                "Every pattern below matches a complete identifier."
            ),
            "",
            "| Kind | Separator | Pattern | Examples | Reason |",
            "|---|---|---|---|---|",
        ]
    )
    for entry in data["kinds"].values():
        kind_col = md_cell(entry["title"])
        sep_col = (
            md_cell(entry["separator"])
            if entry["separator"] == "case"
            else md_code(entry["separator"])
        )
        pat_col = md_code(entry["pattern"])
        ex_col = ", ".join(md_code(ex) for ex in entry["examples"])
        reason_col = md_cell(entry["summary"])
        lines.append(f"| {kind_col} | {sep_col} | {pat_col} | {ex_col} | {reason_col} |")

    exception_kinds = [
        entry for entry in data["kinds"].values() if entry.get("allowed_exceptions")
    ]
    if exception_kinds:
        lines.extend(
            [
                "",
                "### Allowed Legacy Exceptions",
                "",
                (
                    "Established public names that predate a rule stay valid only when "
                    "the registry lists them below. New names must match the pattern."
                ),
                "",
                "| Kind | Allowed Exceptions |",
                "|---|---|",
            ]
        )
        for entry in exception_kinds:
            kind_col = md_cell(entry["title"])
            exc_col = ", ".join(md_code(ex) for ex in entry["allowed_exceptions"])
            lines.append(f"| {kind_col} | {exc_col} |")

    lines.extend(
        [
            "",
            "## Shared Strings",
            "",
            (
                "Common prefixes, bundle identifiers, custom elements, program names, and file extensions "
                "come from one canonical definition. "
                "Code generators copy these values into C++, Python, and TypeScript."
            ),
            "",
            "| Name | Category | Value | Meaning |",
            "|---|---|---|---|",
        ]
    )
    for entry_id, entry in data["fixed"].items():
        name_col = md_code(entry_id)
        cat_col = md_code(entry["category"])
        val_col = md_code(entry["value"])
        meaning_col = md_cell(entry["summary"])
        lines.append(f"| {name_col} | {cat_col} | {val_col} | {meaning_col} |")

    lines.extend(
        [
            "",
            "## Retired Names",
            "",
            (
                "A retired word has a replacement, and new text uses the replacement. "
                "The scan reads the text files that Git tracks, tests included. "
                "It skips third-party code, generated files, `registry/names.toml` and the fixtures of "
                "the registry tests. "
                "For a word with the rule No Use, `tools/registry/registry.py --check` fails on each use outside "
                "the allowed paths, which keep the word by design."
            ),
            "",
            (
                "For a word with the rule No New Use, the rename items of the plan still remove uses. "
                "`tools/registry/registry.py --check-retired` counts the uses of each name at the base commit and "
                "in the tree, and it fails when a count rises. Thus a move, a split or a removal passes. "
                "`tools/registry/registry.py --retired-uses` lists the remaining uses. "
                "[Naming](../development/code-conventions.md#naming) in Code Conventions gives the rule."
            ),
            "",
            (
                "The Scanned As column tells how the scan finds a word. A word with no other meaning is found "
                "in documentation prose and in interface text, which is a string with a space in code and data "
                "files. A word that keeps another meaning, such as view or session, is found only through the "
                "exact names that carry the retired meaning. The scan finds each name in all the text of a "
                "file, code and comments included."
            ),
            "",
            "| Retired Word | Replacement | Retired Date | Scanned As | Rule | Allowed Paths | Reason |",
            "|---|---|---|---|---|---|---|",
        ]
    )
    for entry in data["retired"].values():
        term_col = md_cell(entry["term"])
        repl_col = md_cell(entry["replaced_by"])
        date_col = md_cell(entry["retired_on"])
        names = entry.get("names")
        scan_col = ", ".join(md_code(name) for name in names) if names else "Prose and interface text"
        rule_col = "No New Use" if entry.get("renaming") else "No Use"
        allowed = entry.get("allowed_paths", [])
        allowed_col = ", ".join(md_code(path) for path in allowed) if allowed else "—"
        reason_col = md_cell(entry["summary"])
        lines.append(
            f"| {term_col} | {repl_col} | {date_col} | {scan_col} | {rule_col} | {allowed_col} | {reason_col} |"
        )

    return "\n".join(lines) + "\n"


def _glossary_sort_key(term: str) -> str:
    return term.strip("`").casefold()


def _glossary_term_label(term: str) -> str:
    """Return the Glossary label: a code term as written, and a word with a capital first letter."""
    return term[0].upper() + term[1:]


def render_names_glossary_terms(data: dict[str, Any]) -> str:
    """Render the sorted Terms table for docs/reference/glossary.md."""
    lines = [
        f"<!-- {gen_banner('names')} -->",
        "| Term | Meaning |",
        "|---|---|",
    ]
    for entry in sorted(data["terms"].values(), key=lambda e: _glossary_sort_key(e["term"])):
        term_col = md_markup(_glossary_term_label(entry["term"]))
        meaning_col = md_markup(entry["summary"])
        lines.append(f"| {term_col} | {meaning_col} |")
    return "\n".join(lines) + "\n"


def render_names_glossary_table(data: dict[str, Any]) -> str:
    """Render the sorted Product Surfaces table for docs/reference/glossary.md."""
    lines = [
        f"<!-- {gen_banner('names')} -->",
        "| Product | Code Name | Meaning |",
        "|---|---|---|",
    ]
    sorted_products = sorted(
        data["products"].items(),
        key=lambda item: (item[1]["title"].casefold(), item[0]),
    )
    for _, entry in sorted_products:
        product_col = md_cell(entry["title"])
        code_col = _format_code_names_cell(entry["code_names"])
        meaning_col = md_cell(entry.get("glossary", entry["summary"]))
        lines.append(f"| {product_col} | {code_col} | {meaning_col} |")
    return "\n".join(lines) + "\n"


def _is_user_facing_literal(text: str) -> bool:
    return " " in text and any(ch.isascii() and ch.isalpha() for ch in text)


def _compile_retired_term_regex(term: str, *, case_sensitive: bool) -> re.Pattern[str]:
    flags = 0 if case_sensitive else re.IGNORECASE
    if term.endswith("."):
        return re.compile(r"(?<![A-Za-z0-9_-])" + re.escape(term), flags)
    return re.compile(
        r"(?<![A-Za-z0-9_./-])" + re.escape(term) + r"s?(?![A-Za-z0-9_/-]|\.[A-Za-z0-9_])",
        flags,
    )


def _strip_html_comments_line(line: str, in_comment: bool) -> tuple[str, bool]:
    out: list[str] = []
    i = 0
    n = len(line)
    while i < n:
        if in_comment:
            end = line.find("-->", i)
            if end == -1:
                return "".join(out), True
            i = end + 3
            in_comment = False
            out.append(" ")
        else:
            start = line.find("<!--", i)
            if start == -1:
                out.append(line[i:])
                break
            out.append(line[i:start])
            i = start + 4
            in_comment = True
    return "".join(out), in_comment


def _strip_md_inline_code(line: str) -> str:
    """Replace CommonMark inline code spans with spaces."""
    out: list[str] = []
    i = 0
    n = len(line)
    while i < n:
        if line[i] != "`":
            out.append(line[i])
            i += 1
            continue
        j = i
        while j < n and line[j] == "`":
            j += 1
        ticks = j - i
        k = j
        close_end = -1
        while k < n:
            if line[k] == "`":
                m = k
                while m < n and line[m] == "`":
                    m += 1
                if m - k == ticks:
                    close_end = m
                    break
                k = m
            else:
                k += 1
        if close_end != -1:
            out.append(" ")
            i = close_end
        else:
            out.append(line[i:j])
            i = j
    return "".join(out)


def _format_line_list(line_numbers: list[int], limit: int = 5) -> str:
    if len(line_numbers) <= limit:
        return ",".join(str(num) for num in line_numbers)
    head = ",".join(str(num) for num in line_numbers[:limit])
    return f"{head} (+{len(line_numbers) - limit} more)"


def _should_skip_walk_dir(
    dirname: str, skip_dirs: frozenset[str] = NAMES_WALK_SKIP_DIRS
) -> bool:
    return dirname in skip_dirs or dirname.startswith("cmake-build-")


_RETIRED_EDGE_CHARS = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")


def _retired_name_positions(text: str, name: str, *, case_sensitive: bool) -> list[int]:
    """Return the start of each use of an exact name as a whole token.

    A name that starts or ends with a letter, a digit or an underscore does not match where one
    of these characters or a dash continues it, thus `old-name` does not match
    `--old-name-height`. A name that starts or ends with another character, such as a quote,
    a dash or a dot, matches as written.
    """
    head = name[0].isalnum() or name[0] == "_"
    tail = name[-1].isalnum() or name[-1] == "_"
    if case_sensitive:
        starts: list[int] = []
        pos = text.find(name)
        while pos != -1:
            starts.append(pos)
            pos = text.find(name, pos + 1)
    else:
        starts = [m.start() for m in re.finditer(re.escape(name), text, re.IGNORECASE)]
    size = len(name)
    return [
        pos
        for pos in starts
        if not (head and pos > 0 and text[pos - 1] in _RETIRED_EDGE_CHARS)
        and not (tail and pos + size < len(text) and text[pos + size] in _RETIRED_EDGE_CHARS)
    ]


def _path_is_allowed(rel_file: str, allowed_paths: list[str]) -> bool:
    """Return whether an allowed path, a file or a folder, covers the file."""
    for allowed in allowed_paths:
        norm = allowed.replace("\\", "/").rstrip("/")
        if rel_file == norm or rel_file.startswith(norm + "/"):
            return True
    return False


def _retired_skip_rel() -> frozenset[str]:
    # A file that the registry generates follows its source, which the scan reads.
    generated = {target.rel for handler in HANDLERS.values() for target in handler.full_targets}
    return NAMES_RETIRED_SKIP_REL | generated | {REGISTRIES_INDEX_REL}


def _retired_scan_dir_ok(rel_dir: str, skip_rel: frozenset[str]) -> bool:
    """Return whether the retired scan reads the folder at this relative path."""
    parts = [] if rel_dir in ("", ".") else rel_dir.split("/")
    for depth, part in enumerate(parts):
        if (
            part in NAMES_RETIRED_SKIP_DIRS
            or part.startswith("cmake-build-")  # Local CMake build folders.
            # Hidden folders hold Git data, local environments and tool settings. .github holds workflows.
            or (part.startswith(".") and part != ".github")
            or "/".join(parts[: depth + 1]) in skip_rel
        ):
            return False
    return True


def _retired_scan_reads(skip_rel: frozenset[str]) -> Callable[[str], bool]:
    """Return the test of a relative path that selects the files of the retired scan."""

    def reads(rel_file: str) -> bool:
        path = pathlib.PurePosixPath(rel_file)
        return (
            path.suffix in NAMES_RETIRED_SCAN_SUFFIXES
            and not rel_file.startswith(NAMES_RETIRED_SKIP_TEST_PREFIX)
            and rel_file not in skip_rel
            and _retired_scan_dir_ok(path.parent.as_posix(), skip_rel)
        )

    return reads


def _retired_files(root: pathlib.Path) -> Iterator[tuple[str, str]]:
    """Native registry checks read every selected file without the documentation packages."""
    return git_base.tree_texts(root, _retired_scan_reads(_retired_skip_rel()))


def _retired_tree_texts(root: pathlib.Path, issues: list[str] | None = None) -> Iterator[tuple[str, str]]:
    """Count a verified copy only at its source. Keep line numbers for diagnostics."""
    from tools.docs import bound_tables

    if issues is None:
        issues = []
    scanned = set()
    pages = []
    for path, text in _retired_files(root):
        scanned.add(path)
        if path.startswith("docs/") and path.endswith(".md"):
            pages.append((path, text))
        else:
            yield path, text

    # A reader can name several files, including files the scan skips.
    for path, text in pages:
        try:
            _, verified = bound_tables.process_page(root, path, text, issues=issues)
        except ValueError as error:
            issues.append(f"{path}: {error}")
            yield path, text
            continue
        lines = text.splitlines(keepends=True)
        for block, sources in verified:
            if all(pathlib.PurePath(source).as_posix() in scanned for source in sources):
                for index in range(block.start - 1, block.end):
                    line = lines[index]
                    lines[index] = line.removeprefix(line.rstrip("\r\n"))
        yield path, "".join(lines)


def _markdown_prose_lines(text: str) -> list[tuple[int, str]]:
    """Return the prose of each Markdown line, without fenced code, inline code and HTML comments."""
    lines: list[tuple[int, str]] = []
    fence_char: str | None = None
    fence_len = 0
    in_comment = False
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        if fence_char is not None:
            stripped = raw_line.lstrip(" ")
            rest = stripped.rstrip(" \t")
            if (
                len(raw_line) - len(stripped) <= 3
                and len(rest) >= fence_len
                and set(rest) == {fence_char}
            ):
                fence_char = None
                fence_len = 0
            continue
        if not in_comment:
            fence_match = _MD_FENCE_OPEN_RE.match(raw_line)
            if fence_match is not None:
                marker, info = fence_match.group(1), fence_match.group(2)
                if not (marker[0] == "`" and "`" in info):
                    fence_char = marker[0]
                    fence_len = len(marker)
                    continue
        clean_line, in_comment = _strip_html_comments_line(raw_line, in_comment)
        prose = _strip_md_inline_code(clean_line)
        if prose.strip():
            lines.append((lineno, prose))
    return lines


def _toml_strings(value: Any) -> list[str]:
    if isinstance(value, str):
        return [value]
    if isinstance(value, dict):
        return [s for item in value.values() for s in _toml_strings(item)]
    if isinstance(value, list):
        return [s for item in value for s in _toml_strings(item)]
    return []


def _interface_strings(suffix: str, rel_file: str, text: str) -> list[str]:
    """Return the strings with a space of a code or data file: the text that a person reads."""
    if suffix == ".py":
        try:
            literals = _extract_python_strings(text.encode("utf-8"), rel_file)
        except ValueError:
            literals = []  # A test fixture that is not valid Python has no interface text.
    elif suffix == ".toml":
        try:
            literals = _toml_strings(tomllib.loads(text))
        except tomllib.TOMLDecodeError:
            literals = []  # A test fixture that is not valid TOML has no interface text.
    elif suffix in NAMES_RETIRED_CODE_SUFFIXES or suffix == ".json":
        # JSON strings have the syntax of C strings.
        literals, _ = _extract_clike_strings_and_code(text, is_js_ts=suffix in ENV_JS_TS_SUFFIXES)
    else:
        literals = []
    return [lit for lit in literals if _is_user_facing_literal(lit)]


def _package_reexports(text: str) -> set[int]:
    """A package split needs an explicit import for the API reference. __all__ already counts the export."""
    from tools.docs.check_api_reference import module_all

    try:
        tree = ast.parse(text)
        exports = set(module_all(tree))
    except (SyntaxError, TypeError, ValueError):
        return set()  # Count every use if the file or its export list cannot be read.

    # AST columns count UTF-8 bytes. The name scan counts characters from the start of the file.
    lines = text.encode("utf-8").splitlines(keepends=True)
    offsets = list(accumulate((len(line.decode("utf-8")) for line in lines), initial=0))
    positions = set()
    for node in tree.body:
        if not isinstance(node, ast.ImportFrom) or node.level != 1 or not node.module:
            continue
        for alias in node.names:
            if alias.asname is None and alias.name in exports:
                row = alias.lineno - 1
                prefix = lines[row][:alias.col_offset].decode("utf-8")
                positions.add(offsets[row] + len(prefix))
    return positions


@dataclass
class _RetiredHit:
    """The uses of one retired entry in one file."""

    counts: Counter[str]  # Uses by name, or by the word itself for an entry with no names.
    detail: str  # The place of the uses, for a person.


def _scan_retired_texts(
    files: Iterable[tuple[str, str]], retired: dict[str, Any]
) -> dict[str, dict[str, _RetiredHit]]:
    """Return, for each retired entry, the files that use it. Both sides of a comparison use it."""
    # Each rule is (entry id, prose pattern or None for a names entry, texts, folded texts,
    # case-sensitive). A rule reads a file only when the file holds one of its texts, because a
    # substring test costs far less than a pattern and the extraction of strings.
    rules: list[tuple[str, re.Pattern[str] | None, tuple[str, ...], tuple[str, ...], bool]] = []
    for entry_id, entry in retired.items():
        names = entry.get("names")
        case_sensitive = entry["case_sensitive"]
        texts = tuple(names if names else [entry["term"]])
        quick = texts if case_sensitive else tuple(text.casefold() for text in texts)
        rx = None if names else _compile_retired_term_regex(entry["term"], case_sensitive=case_sensitive)
        rules.append((entry_id, rx, texts, quick, case_sensitive))

    uses: dict[str, dict[str, _RetiredHit]] = {entry_id: {} for entry_id in retired}
    for rel_file, text in files:
        path = pathlib.PurePosixPath(rel_file)
        prose_lines: list[tuple[int, str]] | None = None
        interface: list[str] | None = None
        line_starts: list[int] | None = None
        reexports: set[int] | None = None
        folded: str | None = None
        for entry_id, rx, texts, quick, case_sensitive in rules:
            if case_sensitive:
                haystack = text
            else:
                if folded is None:
                    folded = text.casefold()
                haystack = folded
            present = [name for name, plain in zip(texts, quick) if plain in haystack]
            if not present:
                continue
            if rx is None:
                positions: dict[str, list[int]] = {}
                for name in present:
                    starts = _retired_name_positions(text, name, case_sensitive=case_sensitive)
                    if starts and path.name == "__init__.py" and retired[entry_id].get("renaming"):
                        if reexports is None:
                            reexports = _package_reexports(text)
                        starts = [pos for pos in starts if pos not in reexports]
                    if starts:
                        positions[name] = starts
                if positions:
                    if line_starts is None:
                        line_starts = [m.end() for m in re.finditer("\n", text)]
                    line_numbers = sorted(
                        {
                            bisect.bisect_right(line_starts, pos) + 1
                            for starts in positions.values()
                            for pos in starts
                        }
                    )
                    uses[entry_id][rel_file] = _RetiredHit(
                        Counter({name: len(starts) for name, starts in positions.items()}),
                        f"{', '.join(repr(name) for name in sorted(positions))} at line "
                        f"{_format_line_list(line_numbers)}",
                    )
            elif path.suffix in NAMES_RETIRED_MARKDOWN_SUFFIXES:
                if prose_lines is None:
                    prose_lines = _markdown_prose_lines(text)
                found = [(num, len(rx.findall(line))) for num, line in prose_lines]
                found = [(num, count) for num, count in found if count]
                if found:
                    uses[entry_id][rel_file] = _RetiredHit(
                        Counter({texts[0]: sum(count for _, count in found)}),
                        f"line {_format_line_list([num for num, _ in found])}",
                    )
            else:
                if interface is None:
                    interface = _interface_strings(path.suffix, rel_file, text)
                found_counts = [len(rx.findall(lit)) for lit in interface]
                strings = sum(1 for count in found_counts if count)
                if strings:
                    uses[entry_id][rel_file] = _RetiredHit(
                        Counter({texts[0]: sum(found_counts)}), f"{strings} interface string(s)"
                    )
    return uses


def check_retired_names(root: pathlib.Path, retired: dict[str, Any]) -> list[str]:
    """Fail on a use of a retired word outside its allowed paths, for an entry with no rename."""
    final = {entry_id: entry for entry_id, entry in retired.items() if not entry.get("renaming")}
    issues: list[str] = []
    uses = _scan_retired_texts(_retired_files(root), final)
    for entry_id, entry in final.items():
        for rel_file, hit in sorted(uses[entry_id].items()):
            if not _path_is_allowed(rel_file, entry.get("allowed_paths", [])):
                issues.append(
                    f"retired word {entry['term']!r} (-> {entry['replaced_by']!r}) in "
                    f"{rel_file}: {hit.detail}"
                )
    return issues


def _retired_counts(found: dict[str, _RetiredHit], allowed_paths: list[str]) -> dict[str, Counter[str]]:
    counts: dict[str, Counter[str]] = {}
    for rel_file, hit in found.items():
        if not _path_is_allowed(rel_file, allowed_paths):
            for name, count in hit.counts.items():
                counts.setdefault(name, Counter())[rel_file] = count
    return counts


def check_retired_against_base(root: pathlib.Path, retired: dict[str, Any], base_sha: str) -> list[str]:
    """Fail when a name or a word of an entry in rename has more uses than at the base commit.

    The check counts uses, not files, thus a move, a split or a removal of a use passes.
    """
    renaming = {entry_id: entry for entry_id, entry in retired.items() if entry.get("renaming")}
    issues: list[str] = []
    now = _scan_retired_texts(_retired_tree_texts(root, issues), renaming)
    # Readers resolve paths and globs under one root. They need the declarations
    # of the base commit, even when the working tree no longer has those files.
    with tempfile.TemporaryDirectory() as folder:
        base_root = pathlib.Path(folder)
        for name, data in git_base.base_blobs(root, base_sha, lambda _: True):
            path = base_root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        base_issues: list[str] = []
        then = _scan_retired_texts(_retired_tree_texts(base_root, base_issues), renaming)
        issues.extend(f"base {base_sha[:12]}: {error}" for error in base_issues)
    for entry_id, entry in renaming.items():
        allowed = entry.get("allowed_paths", [])
        for key, current, base, paths in git_base.growth(
            _retired_counts(now[entry_id], allowed), _retired_counts(then[entry_id], allowed)
        ):
            grew = [f"{path} ({now[entry_id][path].detail})" for path in paths]
            issues.append(
                f"retired word {entry['term']!r} (-> {entry['replaced_by']!r}): {key!r} has "
                f"{current} use(s), {base} at base {base_sha[:12]}. "
                f"More uses in: {'; '.join(grew)}"
            )
    return issues


def report_retired_uses(root: pathlib.Path, retired: dict[str, Any]) -> str:
    """Return the remaining uses of each retired word in the working tree, for a person."""
    uses = _scan_retired_texts(_retired_tree_texts(root), retired)
    lines: list[str] = []
    for entry_id, entry in retired.items():
        found = uses[entry_id]
        allowed = entry.get("allowed_paths", [])
        total = sum(files.total() for files in _retired_counts(found, allowed).values())
        rule = "no new use" if entry.get("renaming") else "no use"
        lines.append(
            f"[retired.{entry_id}] {entry['term']} -> {entry['replaced_by']} ({rule}): "
            f"{total} use(s) outside allowed paths"
        )
        for rel_file, hit in sorted(found.items()):
            mark = " [allowed path]" if _path_is_allowed(rel_file, allowed) else ""
            lines.append(f"    {rel_file}: {hit.detail}{mark}")
    return "\n".join(lines) + "\n"


def _check_structured_separators(
    root: pathlib.Path,
    allowed_env_exceptions: list[str] | set[str] | None = None,
) -> list[str]:
    """Check naming separator rules on the seven structured sources."""
    violations: list[str] = []
    env_exceptions_list = list(allowed_env_exceptions or ())
    env_exceptions = set(env_exceptions_list)

    # 1. src/core/commands/command_table.json
    cmd_table_rel = "src/core/commands/command_table.json"
    cmd_table_path = root / cmd_table_rel
    if cmd_table_path.is_file():
        try:
            payload = json.loads(cmd_table_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            payload = None
        if isinstance(payload, dict) and isinstance(payload.get("commands"), list):
            for entry in payload["commands"]:
                if isinstance(entry, dict) and isinstance(entry.get("name"), str):
                    cmd_name = entry["name"]
                    if not registry_commands.NAME_RE.fullmatch(cmd_name):
                        violations.append(
                            f"{cmd_table_rel}: command {cmd_name!r} violates dot-hierarchy rule"
                        )

    # 2. Piece folders (**/piece.toml)
    for dirpath, dirs, fnames in os.walk(root):
        dirs[:] = sorted(d for d in dirs if not _should_skip_walk_dir(d))
        if "piece.toml" not in fnames:
            continue
        path = pathlib.Path(dirpath) / "piece.toml"
        if not path.is_file():
            continue
        rel_path = path.relative_to(root)
        rel_file = rel_path.as_posix()
        if len(rel_path.parts) >= 3 and path.parent.name.isdigit():
            folder = path.parent.parent.name
        else:
            folder = path.parent.name
        if not NAMES_ENTRY_ID_RE.fullmatch(folder):
            violations.append(f"{rel_file}: piece folder {folder!r} violates underscore rule")
        try:
            parsed = tomllib.loads(path.read_text(encoding="utf-8"))
        except tomllib.TOMLDecodeError:
            continue
        piece_tbl = parsed.get("piece")
        if isinstance(piece_tbl, dict) and "name" in piece_tbl:
            declared_name = piece_tbl.get("name")
        else:
            declared_name = parsed.get("name")
        if not isinstance(declared_name, str) or declared_name != folder:
            violations.append(
                f"{rel_file}: piece name {declared_name!r} does not match folder {folder!r}"
            )

    # 3. add_executable names (**/CMakeLists.txt and **/*.cmake)
    for dirpath, dirs, fnames in os.walk(root):
        dirs[:] = sorted(
            d for d in dirs if not _should_skip_walk_dir(d, NAMES_CMAKE_SKIP_DIRS)
        )
        dir_path = pathlib.Path(dirpath)
        for fname in sorted(fnames):
            if fname != "CMakeLists.txt" and not fname.endswith(".cmake"):
                continue
            path = dir_path / fname
            if not path.is_file():
                continue
            rel_path = path.relative_to(root)
            if "tests" in rel_path.parts or "examples" in rel_path.parts:
                continue
            rel_file = rel_path.as_posix()
            raw_text = path.read_text(encoding="utf-8", errors="replace")
            stripped_text = re.sub(r"#[^\n]*", "", raw_text)
            seen_targets: set[str] = set()
            for match in _CMAKE_ADD_EXECUTABLE_RE.finditer(stripped_text):
                target = match.group(1).strip('"')
                second = match.group(2)
                if "${" in target:
                    continue
                if second is not None and second.strip('"').upper() in {"IMPORTED", "ALIAS"}:
                    continue
                if target.endswith(NAMES_TEST_TARGET_SUFFIXES):
                    continue
                if target in seen_targets:
                    continue
                seen_targets.add(target)
                if not NAMES_PROGRAM_RE.fullmatch(target):
                    violations.append(
                        f"{rel_file}: add_executable {target!r} violates program dash rule "
                        "'caliper-<word>'"
                    )

    # 4. pyproject.toml scripts (pyproject.toml and src/**/pyproject.toml)
    pyproject_files: list[tuple[pathlib.Path, str]] = []
    root_pyproject = root / "pyproject.toml"
    if root_pyproject.is_file():
        pyproject_files.append((root_pyproject, "pyproject.toml"))
    src_dir = root / "src"
    if src_dir.is_dir():
        for dirpath, dirs, fnames in os.walk(src_dir):
            dirs[:] = sorted(d for d in dirs if not _should_skip_walk_dir(d))
            if "pyproject.toml" in fnames:
                path = pathlib.Path(dirpath) / "pyproject.toml"
                if path.is_file():
                    pyproject_files.append((path, path.relative_to(root).as_posix()))
    for path, rel_file in pyproject_files:
        try:
            parsed = tomllib.loads(path.read_text(encoding="utf-8"))
        except tomllib.TOMLDecodeError:
            continue
        project = parsed.get("project")
        scripts = project.get("scripts") if isinstance(project, dict) else None
        if isinstance(scripts, dict):
            for script_name in scripts:
                if not NAMES_PROGRAM_RE.fullmatch(script_name):
                    violations.append(
                        f"{rel_file}: [project.scripts] {script_name!r} violates program dash rule "
                        "'caliper-<word>'"
                    )

    # 5. Both the package and the pages can register custom elements.
    for web_src_dir in (root / "sdk/js", root / "web/src"):
        for dirpath, dirs, fnames in os.walk(web_src_dir):
            dirs[:] = sorted(d for d in dirs if d not in ENV_SKIP_DIR_PARTS)
            dir_path = pathlib.Path(dirpath)
            for fname in sorted(fnames):
                path = dir_path / fname
                if path.suffix not in ENV_JS_TS_SUFFIXES or not path.is_file():
                    continue
                rel_file = path.relative_to(root).as_posix()
                text = path.read_text(encoding="utf-8", errors="replace")
                _, code = _extract_clike_strings_and_code(
                    text, is_js_ts=True, preserve_quoted_strings=True
                )
                for match in _CUSTOM_ELEMENTS_DEFINE_RE.finditer(code):
                    tag = match.group(1)
                    if not NAMES_ELEMENT_RE.fullmatch(tag):
                        violations.append(
                            f"{rel_file}: customElements.define {tag!r} violates custom element "
                            "rule 'caliper-<word>'"
                        )

    # 6. CALIPER_ environment variable literals
    env_toml_path = root / REGISTRY_DIR_REL / "env.toml"
    if env_toml_path.is_file():
        try:
            env_data = tomllib.loads(env_toml_path.read_text(encoding="utf-8"))
        except tomllib.TOMLDecodeError:
            env_data = {}
        env_entries = env_data.get("entries")
        if isinstance(env_entries, dict):
            for exc_name in env_exceptions_list:
                if exc_name not in env_entries:
                    violations.append(
                        f"{REGISTRY_DIR_REL}/names.toml: [kinds.env_var].allowed_exceptions "
                        f"lists {exc_name!r}, which is not in {REGISTRY_DIR_REL}/env.toml"
                    )
            for var_name, entry in env_entries.items():
                if isinstance(entry, dict) and entry.get("status") == "retired":
                    continue
                if var_name in env_exceptions:
                    continue
                if not NAMES_ENV_VAR_RULE_RE.fullmatch(var_name):
                    violations.append(
                        f"{REGISTRY_DIR_REL}/env.toml: env var {var_name!r} violates "
                        "'CALIPER_<AREA>_<NAME>' rule"
                    )
    else:
        for rel_file, tokens in _scan_env_literals(root):
            for tok in tokens:
                if not ENV_VAR_NAME_RE.fullmatch(tok):
                    continue
                if tok in env_exceptions:
                    continue
                if not NAMES_ENV_VAR_RULE_RE.fullmatch(tok):
                    violations.append(
                        f"{rel_file}: env var {tok!r} violates 'CALIPER_<AREA>_<NAME>' rule"
                    )

    # 7. Manifest IDs against folders (**/*.caliper.toml)
    for dirpath, dirs, fnames in os.walk(root):
        dirs[:] = sorted(d for d in dirs if not _should_skip_walk_dir(d))
        dir_path = pathlib.Path(dirpath)
        for fname in sorted(fnames):
            if not fname.endswith(".caliper.toml"):
                continue
            stem = fname.removesuffix(".caliper.toml")
            path = dir_path / fname
            if not path.is_file():
                continue
            rel_file = path.relative_to(root).as_posix()
            try:
                parsed = tomllib.loads(path.read_text(encoding="utf-8"))
            except tomllib.TOMLDecodeError:
                continue
            instrument = parsed.get("instrument")
            if not isinstance(instrument, dict) or "id" not in instrument:
                continue
            inst_id = instrument["id"]
            if not isinstance(inst_id, str):
                violations.append(f"{rel_file}: instrument id {inst_id!r} must be a string")
                continue

            folder = path.parent.name
            id_ok = bool(NAMES_MANIFEST_ID_RE.fullmatch(inst_id))
            if not id_ok:
                violations.append(
                    f"{rel_file}: instrument id {inst_id!r} violates manifest id rule "
                    "'ai.caliperapp.<name>'"
                )
            if not NAMES_ENTRY_ID_RE.fullmatch(stem):
                violations.append(f"{rel_file}: manifest stem {stem!r} violates underscore rule")
            if not NAMES_ENTRY_ID_RE.fullmatch(folder):
                violations.append(
                    f"{rel_file}: manifest folder {folder!r} violates underscore rule"
                )
            if id_ok:
                if inst_id.startswith("ai.caliperapp.test."):
                    id_leaf = inst_id.removeprefix("ai.caliperapp.test.")
                else:
                    id_leaf = inst_id.removeprefix("ai.caliperapp.")
                expected_leaf = stem.replace("_", "-")
                if id_leaf != expected_leaf:
                    violations.append(
                        f"{rel_file}: instrument id leaf {id_leaf!r} does not match stem "
                        f"{stem!r} (expected {expected_leaf!r})"
                    )
            if folder != stem:
                violations.append(
                    f"{rel_file}: manifest folder {folder!r} does not match stem {stem!r}"
                )

    return violations


def check_names(root: pathlib.Path, data: dict[str, Any]) -> list[str]:
    """Check declared copies, retired names, and structured separator rules."""
    issues: list[str] = []

    for entry_id, entry in data["products"].items():
        expected_value = entry["code_names"][0] if entry["code_names"] else entry["title"]
        issues.extend(
            check_entry_copies(
                root, "names", entry_id, entry, expected_value=expected_value, section="products"
            )
        )
    for entry_id, entry in data["kinds"].items():
        issues.extend(
            check_entry_copies(
                root, "names", entry_id, entry, expected_value=entry_id, section="kinds"
            )
        )
    for entry_id, entry in data["fixed"].items():
        issues.extend(
            check_entry_copies(
                root, "names", entry_id, entry, expected_value=entry["value"], section="fixed"
            )
        )
    for entry_id, entry in data["terms"].items():
        issues.extend(
            check_entry_copies(
                root, "names", entry_id, entry, expected_value=entry["term"], section="terms"
            )
        )
    for entry_id, entry in data["retired"].items():
        issues.extend(
            check_entry_copies(
                root, "names", entry_id, entry, expected_value=entry["term"], section="retired"
            )
        )

    env_kind = data["kinds"].get("env_var", {})
    allowed_env_exceptions = env_kind.get("allowed_exceptions", [])
    violations = check_retired_names(root, data["retired"])
    violations.extend(_check_structured_separators(root, allowed_env_exceptions))
    issues.extend(f"names: {violation}" for violation in violations)

    return issues


# ---------------------------------------------------------------------------
# Limits registry
# ---------------------------------------------------------------------------


def _is_valid_limit_scalar(val: Any) -> bool:
    if isinstance(val, bool):
        return False
    if isinstance(val, int):
        return True
    if isinstance(val, float):
        return math.isfinite(val)
    if isinstance(val, str):
        return bool(val.strip())
    return False


def _allowed_derive_rules(limit_class: str) -> frozenset[str]:
    if limit_class == "memory_budget":
        return LIMITS_MEMORY_BUDGET_RULES
    if limit_class == "result_cap":
        return LIMITS_RESULT_CAP_RULES
    return LIMITS_OTHER_DERIVE_RULES


def validate_limits(data: dict[str, Any]) -> None:
    """Validate registry/limits.toml."""
    validate_schema_version("limits", data)
    reg_rel = f"{REGISTRY_DIR_REL}/limits.toml"

    unknown_top = sorted(set(data.keys()) - LIMITS_TOP_LEVEL_KEYS)
    if unknown_top:
        raise ValueError(f"{reg_rel}: unknown top-level key(s): {', '.join(unknown_top)}")

    limits = data.get("limit")
    if not isinstance(limits, dict) or not limits:
        raise ValueError(f"{reg_rel}: [limit] must be a non-empty table")

    for limit_id, entry in limits.items():
        if not isinstance(limit_id, str) or not LIMITS_ENTRY_ID_RE.fullmatch(limit_id):
            raise ValueError(
                f"{reg_rel}: [limit] entry id {limit_id!r} must match ^[a-z][a-z0-9_]*$"
            )
        ctx = f"{reg_rel}: [limit.{limit_id}]"
        if not isinstance(entry, dict):
            raise ValueError(f"{ctx} must be a table")  # noqa: TRY004

        unknown = sorted(set(entry.keys()) - LIMITS_ENTRY_KEYS)
        if unknown:
            raise ValueError(f"{ctx} has unknown key(s): {', '.join(unknown)}")

        limit_class = entry.get("class")
        if not isinstance(limit_class, str) or limit_class not in VALID_LIMIT_CLASSES:
            allowed_classes = ", ".join(VALID_LIMIT_CLASSES)
            raise ValueError(
                f"{ctx}.class must be one of {allowed_classes}, got {limit_class!r}"
            )

        has_value = "value" in entry
        has_derive = "derive" in entry

        if limit_class in LIMITS_DYNAMIC_CLASSES and has_value:
            raise ValueError(
                f"{ctx}: fixed 'value' is forbidden for class {limit_class!r}; "
                f"use 'derive' instead"
            )

        if has_value and has_derive:
            raise ValueError(f"{ctx} must not specify both 'value' and 'derive'")

        validate_common_entry(
            "limits",
            limit_id,
            entry,
            allow_value_groups=has_value,
            section="limit",
        )
        if entry["status"] == "active" and not entry["copies"]:
            raise ValueError(f"{ctx}.copies must be non-empty when status is 'active'")

        if entry["status"] == "active":
            if limit_class in LIMITS_DYNAMIC_CLASSES and not has_derive:
                raise ValueError(f"{ctx}.derive is required for active {limit_class!r} entries")
            if not has_value and not has_derive:
                raise ValueError(
                    f"{ctx} must specify either 'value' or 'derive' when status is 'active'"
                )

        if has_value:
            value = entry["value"]
            if not _is_valid_limit_scalar(value):
                raise ValueError(
                    f"{ctx}.value must be a non-boolean int, finite float, or non-empty string"
                )
            validate_copy_value_parts(
                "limits", limit_id, entry["copies"], expected_value=value, section="limit"
            )

        if has_derive:
            derive = entry["derive"]
            if not isinstance(derive, dict) or not derive:
                raise ValueError(f"{ctx}.derive must be a non-empty table")
            rule = derive.get("rule")
            allowed_rules = _allowed_derive_rules(limit_class)
            if not isinstance(rule, str) or rule not in allowed_rules:
                allowed_list = ", ".join(sorted(allowed_rules))
                raise ValueError(
                    f"{ctx}.derive.rule must be one of {allowed_list} for class "
                    f"{limit_class!r}, got {rule!r}"
                )
            is_dynamic = limit_class in LIMITS_DYNAMIC_CLASSES
            for dkey, dval in derive.items():
                if not isinstance(dkey, str) or not dkey.strip():
                    raise ValueError(f"{ctx}.derive keys must be non-empty strings")
                if is_dynamic and dkey in LIMITS_FORBIDDEN_DERIVE_KEYS:
                    raise ValueError(
                        f"{ctx}.derive must not contain fixed cap key {dkey!r} "
                        f"for class {limit_class!r}"
                    )
                if not _is_valid_limit_scalar(dval):
                    raise ValueError(
                        f"{ctx}.derive.{dkey} must be a non-boolean int, finite float, "
                        f"or non-empty string"
                    )
                if is_dynamic and isinstance(dval, int) and not isinstance(dval, bool):
                    raise ValueError(
                        f"{ctx}.derive.{dkey} encodes a fixed integer count or byte value "
                        f"({dval!r}), which is forbidden for class {limit_class!r}"
                    )
                if is_dynamic and isinstance(dval, str) and dkey not in {"rule", "formula"}:
                    allow_range_key = (
                        rule == "stream_parts"
                        and dkey
                        in {
                            "base",
                            "cap",
                            "part",
                            "part_size",
                            "part_bytes",
                            "chunk",
                            "chunk_size",
                            "chunk_bytes",
                        }
                    ) or (
                        rule == "cursor_paging"
                        and dkey in {"page", "page_size", "default_page"}
                    )
                    if not allow_range_key and _LIMITS_FIXED_BYTE_OR_COUNT_RE.fullmatch(dval):
                        raise ValueError(
                            f"{ctx}.derive.{dkey} encodes a fixed byte or count value "
                            f"({dval!r}), which is forbidden for class {limit_class!r}"
                        )
            if "share" in derive:
                share = derive["share"]
                if (
                    isinstance(share, bool)
                    or not isinstance(share, (int, float))
                    or not math.isfinite(share)
                    or not (0.0 < float(share) <= 1.0)
                ):
                    raise ValueError(
                        f"{ctx}.derive.share must be a finite number in (0, 1], "
                        f"got {share!r}"
                    )

        if "floor" in entry:
            floor = entry["floor"]
            if not isinstance(floor, str) or not floor.strip():
                raise ValueError(f"{ctx}.floor must be a non-empty string when present")

        if "env" in entry:
            env = entry["env"]
            if isinstance(env, str):
                if not ENV_VAR_NAME_RE.fullmatch(env):
                    raise ValueError(f"{ctx}.env {env!r} must match ^CALIPER_[A-Z0-9_]+$")
            elif isinstance(env, list) and env:
                seen_env: set[str] = set()
                for idx, item in enumerate(env):
                    if not isinstance(item, str) or not ENV_VAR_NAME_RE.fullmatch(item):
                        raise ValueError(
                            f"{ctx}.env[{idx}] ({item!r}) must match ^CALIPER_[A-Z0-9_]+$"
                        )
                    if item in seen_env:
                        raise ValueError(f"{ctx}.env contains duplicate variable {item!r}")
                    seen_env.add(item)
            else:
                raise ValueError(
                    f"{ctx}.env must be a CALIPER_* string or a non-empty list of "
                    f"unique CALIPER_* strings"
                )


def _format_limit_rule_or_value(entry: dict[str, Any]) -> str:
    if "value" in entry:
        base = md_code(str(entry["value"]))
        if "floor" in entry:
            return f"{base}, floor {md_cell(entry['floor'])}"
        return base

    derive = entry["derive"]
    rule = str(derive["rule"])
    extras = [f"{k}={derive[k]}" for k in sorted(derive) if k != "rule"]
    text = f"{rule} ({', '.join(extras)})" if extras else rule
    if "floor" in entry:
        text = f"{text}, floor {entry['floor']}"
    return md_cell(text)


def _format_limit_override(entry: dict[str, Any]) -> str:
    env = entry.get("env")
    if env is None:
        return "None"
    if isinstance(env, str):
        return md_code(env)
    return ", ".join(md_code(name) for name in env)


def render_limits_python(data: dict[str, Any]) -> str:
    """Render the fixed limits that declare a copy in the Caliper Py binding."""
    lines = [f'"""Python constants for the fixed limits in Caliper Py. {gen_banner("limits")}"""', ""]
    for limit_id, entry in data["limit"].items():
        # A retired or derived limit cannot supply a current constant at generation time.
        if entry["status"] != "active" or "value" not in entry:
            continue
        if any(copy["file"] == LIMITS_PYTHON_REL for copy in entry["copies"]):
            # The binding imports uppercase names. Python literals preserve the declared types.
            lines.append(f"{limit_id.upper()} = {entry['value']!r}")
    return "\n".join(lines) + "\n"


def render_limits_page(data: dict[str, Any]) -> str:
    """Render docs/reference/limits.md from registry/limits.toml."""
    limits: dict[str, Any] = data["limit"]
    lines = [
        f"<!-- {gen_banner('limits')} -->",
        "# Product Limits",
        "",
        (
            "Caliper records every product limit in `registry/limits.toml`. "
            "Memory budgets scale with hardware memory, "
            "and large results use paging or chunked streams. "
            "Fixed bounds remain only for input safety, silence watchdogs, "
            "and measured tuning constants. "
            "The script `tools/registry/registry.py` validates that file, checks code copies, "
            "and generates this page."
        ),
    ]

    for limit_class, heading, lead_in in LIMITS_CLASS_SECTIONS:
        active_rows = [
            (limit_id, entry)
            for limit_id, entry in limits.items()
            if entry["status"] == "active" and entry["class"] == limit_class
        ]
        if not active_rows:
            continue
        lines.extend(
            [
                "",
                f"## {heading}",
                "",
                lead_in,
                "",
                "| Limit | Rule or Value | Override | Summary | Source |",
                "|---|---|---|---|---|",
            ]
        )
        for limit_id, entry in active_rows:
            limit_col = md_code(limit_id)
            rule_col = _format_limit_rule_or_value(entry)
            override_col = _format_limit_override(entry)
            summary_col = md_cell(entry["summary"])
            source_col = md_cell(entry["source"])
            lines.append(
                f"| {limit_col} | {rule_col} | {override_col} | {summary_col} | {source_col} |"
            )

    retired_rows = [
        (limit_id, entry)
        for limit_id, entry in limits.items()
        if entry["status"] == "retired"
    ]
    if retired_rows:
        lines.extend(
            [
                "",
                "## Retired Limits",
                "",
                (
                    "Retired limits record former fixed caps and name the active rule "
                    "that replaces each entry."
                ),
                "",
                "| Limit | Class | Replacement | Summary | Source |",
                "|---|---|---|---|---|",
            ]
        )
        for limit_id, entry in retired_rows:
            limit_col = md_code(limit_id)
            class_col = md_code(entry["class"])
            repl_col = md_code(entry["replaced_by"])
            summary_col = md_cell(entry["summary"])
            source_col = md_cell(entry["source"])
            lines.append(
                f"| {limit_col} | {class_col} | {repl_col} | {summary_col} | {source_col} |"
            )

    return "\n".join(lines) + "\n"


def check_limits_copies(root: pathlib.Path, data: dict[str, Any]) -> list[str]:
    """Check all code copies declared in registry/limits.toml."""
    issues: list[str] = []
    for limit_id, entry in data["limit"].items():
        expected_value = entry.get("value")
        issues.extend(
            check_entry_copies(
                root,
                "limits",
                limit_id,
                entry,
                expected_value=expected_value,
                section="limit",
            )
        )
    return issues


# ---------------------------------------------------------------------------
# Generic handler for future registry files
# ---------------------------------------------------------------------------


def validate_events(data: dict[str, Any]) -> None:
    validate_schema_version("events", data)
    registry_events.validate(data)


def validate_commands(data: dict[str, Any]) -> None:
    validate_schema_version("commands", data)
    registry_commands.validate(data)


def _make_generic_handler(name: str) -> RegistryHandler:
    def validate(data: dict[str, Any]) -> None:
        validate_schema_version(name, data)
        if "entries" not in data:
            return
        entries = data["entries"]
        if not isinstance(entries, dict):
            raise ValueError(  # noqa: TRY004
                f"{REGISTRY_DIR_REL}/{name}.toml: [entries] must be a table"
            )
        for entry_id, entry in entries.items():
            validate_common_entry(name, entry_id, entry)
            expected_value = entry.get("value")
            if expected_value is not None and (
                isinstance(expected_value, bool)
                or not isinstance(expected_value, (int, float, str))
                or (isinstance(expected_value, str) and not expected_value.strip())
            ):
                raise ValueError(
                    f"{REGISTRY_DIR_REL}/{name}.toml: [entries.{entry_id}].value "
                    f"must be a number or non-empty string when present"
                )
            validate_copy_value_parts(name, entry_id, entry["copies"], expected_value)

    def check_copies(root: pathlib.Path, data: dict[str, Any]) -> list[str]:
        entries = data.get("entries")
        if not isinstance(entries, dict):
            return []
        issues: list[str] = []
        for entry_id, entry in entries.items():
            expected_value = entry.get("value")
            issues.extend(
                check_entry_copies(root, name, entry_id, entry, expected_value=expected_value)
            )
        return issues

    return RegistryHandler(
        name=name,
        validate=validate,
        check_copies=check_copies,
    )


def validate_devices(data: dict[str, Any]) -> None:
    validate_schema_version("devices", data)
    registry_devices.validate(data)


def validate_system_differences(data: dict[str, Any]) -> None:
    validate_schema_version("system_differences", data)
    fields = {"behavior", "mac", "linux", "reason", "detail"}
    if extra := data.keys() - {"schema_version", "difference"}:
        raise ValueError(f"system_differences: unknown fields {sorted(extra)}")
    rows = data.get("difference", [])
    if not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows):
        raise ValueError("system_differences: expected an array of tables")
    behaviors = set()
    declared = set()
    for index, row in enumerate(rows):
        context = f"system_differences.difference[{index}]"
        if extra := row.keys() - fields - {"mac_tests", "linux_tests", "shared", "channels", "steps"}:
            raise ValueError(f"{context}: unknown fields {sorted(extra)}")
        if row.get("reason") not in ("package-form", "gpu-interface", "os-service"):
            raise ValueError(f"{context}: unknown reason {row.get('reason')!r}")
        # A system call can differ only below a shared check of its result.
        required = fields.copy()
        if row["reason"] != "package-form" or "shared" in row:
            required.add("shared")
        for field in sorted(required):
            if not isinstance(row.get(field), str) or not row[field].strip():
                raise ValueError(f"{context}.{field}: expected a nonempty string")
        if row["behavior"] in behaviors:
            raise ValueError(f"{context}: duplicate behavior {row['behavior']!r}")
        behaviors.add(row["behavior"])
        for table in ("channels", "steps"):
            if table not in row:
                continue
            items = row[table]
            if not isinstance(items, dict) or not items:
                raise ValueError(f"{context}: expected a table of {table}")
            for key, cells in items.items():
                if (not isinstance(cells, dict) or not cells or cells.keys() - {"mac", "linux"}
                        or any(not isinstance(value, str) or not value.strip() for value in cells.values())):
                    raise ValueError(f"{context}.{table}: invalid system values for {key}")
        for key in ("mac_tests", "linux_tests"):
            if key not in row:
                continue
            if not isinstance(row[key], list) or not row[key]:
                raise ValueError(f"{context}.{key}: expected a nonempty list")
            for name in row[key]:
                if not isinstance(name, str) or not name.strip():
                    raise ValueError(f"{context}.{key}: expected a nonempty test name")
                if name in declared:
                    raise ValueError(f"{context}: duplicate test {name!r}")
                declared.add(name)


HANDLERS: dict[str, RegistryHandler] = {
    "devices": RegistryHandler(
        name="devices",
        validate=validate_devices,
        full_targets=(
            FullTarget("src/compute/devices_gen.h", registry_devices.header),
            FullTarget("src/compute/devices.gen.cmake", registry_devices.cmake),
            FullTarget("sdk/python/caliper/_devices_gen.py", registry_devices.python),
            FullTarget("sdk/js/devices.gen.ts", registry_devices.typescript),
        ),
        block_targets=(
            BlockTarget(
                "sdk/instrument/include/caliper/services/device_v1.h",
                "    // BEGIN generated device kinds",
                "    // END generated device kinds",
                registry_devices.c_enum,
            ),
            BlockTarget(
                "sdk/cpp/include/caliper/caliper.hpp",
                "    // BEGIN generated device types",
                "    // END generated device types",
                registry_devices.cpp_enum,
            ),
            BlockTarget(
                "sdk/python/caliper/_load_stages.py",
                "# BEGIN generated warmup device",
                "# END generated warmup device",
                registry_devices.warmup_device,
            ),
            BlockTarget(
                "sdk/python/caliper/loader_host.py",
                "# BEGIN generated host device",
                "# END generated host device",
                registry_devices.host_device,
            ),
            BlockTarget(
                "sdk/cpp/include/caliper/caliper.hpp",
                "    // BEGIN generated device descriptors",
                "    // END generated device descriptors",
                registry_devices.cpp_devices,
            ),
            BlockTarget(
                "sdk/cpp/include/caliper/caliper.hpp",
                "    // BEGIN generated device accessors",
                "    // END generated device accessors",
                registry_devices.cpp_accessors,
            ),
            BlockTarget(
                "sdk/cpp/include/caliper/caliper.hpp",
                "    // BEGIN generated buffer factories",
                "    // END generated buffer factories",
                registry_devices.cpp_buffer_factories,
            ),
            BlockTarget(
                "sdk/cpp/include/caliper/embed.hpp",
                "        // BEGIN generated device cases",
                "        // END generated device cases",
                registry_devices.cpp_cases,
            ),
        ),
    ),
    "versions": RegistryHandler(
        name="versions",
        validate=validate_versions,
        full_targets=(
            FullTarget(rel=VERSIONS_CMAKE_REL, render=render_versions_cmake),
            FullTarget(rel=VERSIONS_CPP_REL, render=render_versions_cpp),
            FullTarget(rel=VERSIONS_PYTHON_REL, render=render_versions_python),
            FullTarget(rel=VERSIONS_TS_REL, render=render_versions_ts),
        ),
        block_targets=(
            BlockTarget(
                rel=VERSIONS_DOC_REL,
                begin=VERSIONS_BEGIN_MARKER,
                end=VERSIONS_END_MARKER,
                render=render_versions_table,
            ),
        ),
        check_copies=check_versions_copies,
    ),
    "env": RegistryHandler(
        name="env",
        validate=validate_env,
        full_targets=(
            FullTarget(rel=ENV_HEADER_REL, render=render_env_header),
            FullTarget(rel=ENV_PYTHON_REL, render=render_env_python),
            FullTarget(rel=ENV_TS_REL, render=render_env_ts),
            FullTarget(rel="web/env.gen.ts", render=render_env_web),
            FullTarget(rel="tools/sanitizers/env.gen.zsh", render=render_env_shell),
            FullTarget(rel="tools/registry/env_gen.py", render=render_env_tools),
            FullTarget(rel="cmake/caliper_env.gen.cmake", render=render_env_cmake),
        ),
        block_targets=_make_env_block_targets(),
        check_copies=check_env,
    ),
    "names": RegistryHandler(
        name="names",
        validate=validate_names,
        full_targets=(
            FullTarget(rel=NAMES_HEADER_REL, render=render_names_header),
            FullTarget(rel=NAMES_PYTHON_REL, render=render_names_python),
            FullTarget(rel=NAMES_TS_REL, render=render_names_ts),
            FullTarget(rel=NAMES_DOC_REL, render=render_names_doc),
        ),
        block_targets=(
            BlockTarget(
                rel=NAMES_GLOSSARY_DOC_REL,
                begin=NAMES_GLOSSARY_BEGIN_MARKER,
                end=NAMES_GLOSSARY_END_MARKER,
                render=render_names_glossary_table,
            ),
            BlockTarget(
                rel=NAMES_GLOSSARY_DOC_REL,
                begin=NAMES_GLOSSARY_TERMS_BEGIN_MARKER,
                end=NAMES_GLOSSARY_TERMS_END_MARKER,
                render=render_names_glossary_terms,
            ),
        ),
        check_copies=check_names,
        validate_paths=validate_names_interface_paths,
    ),
    "limits": RegistryHandler(
        name="limits",
        validate=validate_limits,
        full_targets=(
            FullTarget(rel=LIMITS_DOC_REL, render=render_limits_page),
            # Check the complete module so that a removed copy cannot leave a stale constant.
            FullTarget(rel=LIMITS_PYTHON_REL, render=render_limits_python),
        ),
        check_copies=check_limits_copies,
    ),
    "examples": RegistryHandler(
        name="examples",
        validate=validate_examples,
        validate_paths=validate_examples_paths,
        attach=attach_demo_versions,
    ),
    "codes": RegistryHandler(
        name="codes",
        validate=validate_codes,
        full_targets=(
            FullTarget(rel=CODES_HEADER_REL, render=render_codes_header),
            FullTarget(rel=CODES_PYTHON_REL, render=render_codes_python),
            FullTarget(rel=CODES_TS_REL, render=render_codes_ts),
            FullTarget(rel=CODES_DOC_REL, render=render_codes_doc),
        ),
        check_copies=check_codes,
    ),
    "demos": RegistryHandler(
        name="demos",
        validate=validate_demos,
        full_targets=(
            FullTarget(rel=DEMOS_HEADER_REL, render=render_demos_header),
            FullTarget(rel=DEMOS_JSON_REL, render=render_demos_json),
            FullTarget(rel=DEMOS_PYTHON_REL, render=render_demos_python),
        ),
        check_copies=check_demos_copies,
        validate_paths=validate_demos_paths,
    ),
    "events": RegistryHandler(
        name="events",
        validate=validate_events,
        block_targets=(
            BlockTarget("docs/agents/run-control-and-events.md", "<!-- BEGIN generated event kinds -->",
                        "<!-- END generated event kinds -->", registry_events.kind_table),
            BlockTarget("docs/reference/wire-protocol.md", "<!-- BEGIN generated state events -->",
                        "<!-- END generated state events -->", registry_events.reference),
        ),
        full_targets=(
            FullTarget(rel="src/core/events_gen.h", render=registry_events.header),
            FullTarget(rel="src/core/events_json.gen.h", render=registry_events.codec),
        ),
    ),
    "messages": RegistryHandler(
        name="messages",
        validate=registry_messages.validate,
        attach=registry_messages.document,
        full_targets=(FullTarget(rel=registry_messages.OUTPUT, render=registry_messages.render),),
    ),
    "commands": RegistryHandler(
        name="commands",
        validate=validate_commands,
        attach=registry_commands.attach,
        check_copies=registry_commands.check_blueprint,
        block_targets=(
            BlockTarget(registry_commands.BLUEPRINT_REL,
                        '  "$defs": {', '    "id": { "type": "string", "pattern":',
                        registry_commands.render_piece_lists),
        ),
        full_targets=(
            FullTarget(rel=registry_commands.TABLE_JSON_REL, render=registry_commands.render_table_json),
            FullTarget(rel=registry_commands.ROWS_HEADER_REL, render=registry_commands.render_rows_header),
            FullTarget(rel="src/core/command_keys.gen.h", render=registry_command_keys.render),
            FullTarget(rel=registry_commands.FORMER_NAMES_HEADER_REL,
                       render=registry_commands.render_former_names_header),
            FullTarget(rel=registry_commands.CALLERS_HEADER_REL, render=registry_commands.render_callers_header),
            FullTarget(rel=registry_command_docs.REFERENCE_REL, render=registry_command_docs.render_reference),
            FullTarget(rel=registry_command_bindings.PYTHON_REL, render=registry_command_bindings.render_python),
            FullTarget(rel=registry_command_bindings.PROBES_REL, render=registry_command_bindings.render_probes),
            FullTarget(rel=registry_command_bindings.TRACE_DEFAULTS_REL,
                       render=registry_command_bindings.render_trace_defaults),
            FullTarget(rel=registry_command_bindings.TYPESCRIPT_REL,
                       render=registry_command_bindings.render_typescript),
        ),
    ),
    "cli": RegistryHandler(
        name="cli",
        validate=validate_cli,
        full_targets=(FullTarget(rel=CLI_HEADER_REL, render=render_cli_header),),
    ),
    "offerings": RegistryHandler(
        name="offerings",
        validate=validate_offerings,
        validate_paths=validate_offerings_paths,
    ),
    "system_differences": RegistryHandler(
        name="system_differences",
        validate=validate_system_differences,
    ),
}


# ---------------------------------------------------------------------------
# Core engine
# ---------------------------------------------------------------------------


def resolve_registries(root: pathlib.Path, registry_name: str | None = None) -> list[str]:
    """Return the ordered list of registry names to operate on."""
    if not root.is_dir():
        raise FileNotFoundError(f"repository root does not exist: {root}")
    reg_dir = root / REGISTRY_DIR_REL
    if not reg_dir.is_dir():
        raise FileNotFoundError(f"missing registry directory: {REGISTRY_DIR_REL}/")

    if registry_name is not None:
        if registry_name not in HANDLERS:
            known = ", ".join(KNOWN_REGISTRIES)
            raise ValueError(f"unknown registry {registry_name!r}; expected one of: {known}")
        reg_path = reg_dir / f"{registry_name}.toml"
        if not reg_path.is_file():
            raise FileNotFoundError(
                f"missing registry file: {REGISTRY_DIR_REL}/{registry_name}.toml"
            )
        return [registry_name]

    toml_files: list[pathlib.Path] = []
    for item in sorted(reg_dir.iterdir()):
        if item.suffix != ".toml":
            continue
        if not item.is_file():
            raise ValueError(f"{REGISTRY_DIR_REL}/{item.name} is not a regular file")
        toml_files.append(item)

    unknown = [p.name for p in toml_files if p.stem not in HANDLERS]
    if unknown:
        raise ValueError(
            f"unknown registry file(s) in {REGISTRY_DIR_REL}/: {', '.join(unknown)}"
        )
    if not toml_files:
        raise FileNotFoundError(f"no registry .toml files found in {REGISTRY_DIR_REL}/")

    present = {p.stem for p in toml_files}
    return [name for name in KNOWN_REGISTRIES if name in present]


def load_registry(root: pathlib.Path, name: str) -> dict[str, Any]:
    """Load, parse, and validate one registry file."""
    if name not in HANDLERS:
        known = ", ".join(KNOWN_REGISTRIES)
        raise ValueError(f"unknown registry {name!r}; expected one of: {known}")
    rel = f"{REGISTRY_DIR_REL}/{name}.toml"
    path = root / rel
    if not path.is_file():
        raise FileNotFoundError(f"missing registry file: {rel}")
    try:
        data = tomllib.loads(path.read_text(encoding="utf-8"))
    except tomllib.TOMLDecodeError as exc:
        exc.add_note(rel)
        raise
    handler = HANDLERS[name]
    handler.validate(data)
    if handler.validate_paths is not None:
        handler.validate_paths(root, data)
    if handler.attach is not None:
        data = handler.attach(root, data)
    return data


def check_registries(
    root: pathlib.Path,
    selected: list[str] | None = None,
    *,
    include_index: bool | None = None,
) -> list[str]:
    """Validate the selected registry files and report any generated or copy drift."""
    names = selected if selected is not None else resolve_registries(root)
    loaded = [(HANDLERS[name], load_registry(root, name)) for name in names]

    issues: list[str] = []
    rendered_full: dict[str, str] = {}
    for handler, data in loaded:
        source_rel = f"{REGISTRY_DIR_REL}/{handler.name}.toml"
        for target in handler.full_targets:
            expected = target.render(data)
            rendered_full[target.rel] = expected
            path = root / target.rel
            if not path.is_file():
                issues.append(f"{target.rel}: generated file is missing")
                continue
            actual = path.read_text(encoding="utf-8")
            if actual != expected:
                issues.append(f"{target.rel}: drifted from {source_rel}")

        for target in handler.block_targets:
            path = root / target.rel
            if not path.is_file():
                issues.append(f"{target.rel}: managed file is missing")
                continue
            actual = path.read_text(encoding="utf-8")
            try:
                expected = _replace_marked_block(
                    actual, target.begin, target.end, target.render(data), target.rel
                )
            except ValueError as exc:
                issues.append(str(exc))
                continue
            if actual != expected:
                issues.append(f"{target.rel}: generated block drifted from {source_rel}")

        if handler.check_copies is not None:
            issues.extend(handler.check_copies(root, data))

    if include_index is None:
        include_index = selected is None
    if include_index:
        index_names = names if selected is None else resolve_registries(root)
        index_path = root / REGISTRIES_INDEX_REL
        expected_index = render_registries_index(
            root, index_names, HANDLERS, rendered_docs=rendered_full
        )
        if not index_path.is_file():
            issues.append(f"{REGISTRIES_INDEX_REL}: generated file is missing")
        elif index_path.read_text(encoding="utf-8") != expected_index:
            issues.append(f"{REGISTRIES_INDEX_REL}: drifted from {REGISTRY_DIR_REL}/")

    return issues


def write_registries(
    root: pathlib.Path,
    selected: list[str] | None = None,
    *,
    include_index: bool | None = None,
) -> list[str]:
    """Validate the selected registry files and write all generated files and blocks."""
    names = selected if selected is not None else resolve_registries(root)
    loaded = [(HANDLERS[name], load_registry(root, name)) for name in names]

    outputs: dict[str, str] = {}
    for handler, data in loaded:
        for target in handler.full_targets:
            outputs[target.rel] = target.render(data)
        for target in handler.block_targets:
            if target.rel in outputs:
                existing = outputs[target.rel]
            else:
                path = root / target.rel
                if not path.is_file():
                    raise FileNotFoundError(f"missing managed target: {target.rel}")
                existing = path.read_text(encoding="utf-8")
            outputs[target.rel] = _replace_marked_block(
                existing, target.begin, target.end, target.render(data), target.rel
            )

    if include_index is None:
        include_index = selected is None
    if include_index:
        index_names = names if selected is None else resolve_registries(root)
        outputs[REGISTRIES_INDEX_REL] = render_registries_index(
            root, index_names, HANDLERS, rendered_docs=outputs
        )

    changed: list[str] = []
    for rel, content in outputs.items():
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.is_file() or path.read_text(encoding="utf-8") != content:
            path.write_text(content, encoding="utf-8", newline="\n")
            changed.append(rel)
    return changed


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    mode = parser.add_mutually_exclusive_group(required=False)
    mode.add_argument(
        "--check",
        action="store_true",
        help="fail when any generated copy or code copy drifted (default)",
    )
    mode.add_argument(
        "--write",
        action="store_true",
        help="write all generated files and managed blocks",
    )
    mode.add_argument(
        "--check-retired",
        action="store_true",
        help=(
            "fail when a retired word in rename has more uses in the tree than at the base commit"
        ),
    )
    mode.add_argument(
        "--retired-uses",
        action="store_true",
        help="print the uses of each retired word in the tree, with the files",
    )
    parser.add_argument(
        "--base",
        help=(
            "base commit of --check-retired (default: the merge base of HEAD and origin/main). "
            "CI passes the base of the pull request or of the merge group."
        ),
    )
    parser.add_argument(
        "registry",
        nargs="?",
        help=f"optional registry name ({', '.join(KNOWN_REGISTRIES)})",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    root = args.root.resolve()

    retired_mode = args.check_retired or args.retired_uses
    try:
        # Only registry/names.toml holds retired words, thus these modes take no other registry.
        if retired_mode and args.registry not in (None, "names"):
            raise ValueError("--check-retired and --retired-uses apply only to the names registry")
        if args.base is not None and not args.check_retired:
            raise ValueError("--base applies only to --check-retired")
        if retired_mode:
            retired = load_registry(root, "names")["retired"]
            if args.retired_uses:
                sys.stdout.write(report_retired_uses(root, retired))
                return 0
            base_sha = git_base.resolve(root, args.base, "--check-retired")
            issues = check_retired_against_base(root, retired, base_sha)
            if issues:
                for issue in issues:
                    print(f"registry: names: {issue}", file=sys.stderr)
                print(
                    "Use the replacement of each retired word. "
                    "`python3 tools/registry/registry.py --retired-uses` lists the remaining uses.",
                    file=sys.stderr,
                )
                return 1
            renaming = sum(1 for entry in retired.values() if entry.get("renaming"))
            print(
                f"No retired word has more uses than at base {base_sha[:12]} "
                f"({renaming} word(s) in rename)."
            )
            return 0
        selected = resolve_registries(root, args.registry)
        include_index = args.registry is None
        if args.write:
            changed = write_registries(root, selected, include_index=include_index)
            if changed:
                print(f"Updated {len(changed)} file(s): {', '.join(changed)}")
            else:
                print(f"All generated registry files are already up to date ({', '.join(selected)}).")
            return 0
        issues = check_registries(root, selected, include_index=include_index)
    except (FileNotFoundError, ValueError, tomllib.TOMLDecodeError, subprocess.CalledProcessError) as exc:
        notes = getattr(exc, "__notes__", ())
        detail = f"{notes[0]}: {exc}" if notes else str(exc)
        print(f"registry: {detail}", file=sys.stderr)
        return 2

    if issues:
        for issue in issues:
            print(f"registry: {issue}", file=sys.stderr)
        print(
            "Run `python3 tools/registry/registry.py --write` to regenerate the copies.",
            file=sys.stderr,
        )
        if any(issue.startswith("names: retired word") for issue in issues):
            print(
                "Use the replacement of each retired word. A file that keeps the word by design "
                "goes in the allowed_paths of its entry in registry/names.toml.",
                file=sys.stderr,
            )
        return 1

    print(f"All registry checks passed ({', '.join(selected)}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
