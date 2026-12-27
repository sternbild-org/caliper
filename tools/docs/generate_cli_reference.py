#!/usr/bin/env python3
"""Generate the Caliper CLI usage block and verify bound facts in docs/reference/cli.md.

Reads:
  - src/cli/cli.h
  - src/cli/cli_setup.cpp
  - src/cli/cli_demo.cpp
  - src/cli/cli_commands.cpp
  - src/app/main.cpp
  - src/app/api/api_server.h
  - src/protocol/env_gen.h
  - registry/commands.toml
  - registry/env.toml
  - docs/reference/cli.md

In --check mode (the default), exits 1 when the generated usage block drifts
or any bound option, feature, subcommand, artifact, exit code, Windows limit,
or environment variable disagrees with the sources. Exits 2 on invalid root,
missing required files, malformed markers, unparseable sources, or bad args.

Usage:
  generate_cli_reference.py [--root <repo_root>] [--check | --write]
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys
import tomllib
from dataclasses import dataclass

CLI_DOC_REL = "docs/reference/cli.md"
CLI_H_REL = "src/cli/cli.h"
CLI_SETUP_CPP_REL = "src/cli/cli_setup.cpp"
CLI_DEMO_CPP_REL = "src/cli/cli_demo.cpp"
CLI_COMMANDS_CPP_REL = "src/cli/cli_commands.cpp"
MAIN_CPP_REL = "src/app/main.cpp"
API_SERVER_H_REL = "src/app/api/api_server.h"
ENV_GEN_H_REL = "src/protocol/env_gen.h"
COMMANDS_TOML_REL = "registry/commands.toml"
ENV_TOML_REL = "registry/env.toml"

OPTIONAL_ENV_SOURCE_RELS = (
    "src/app/api/platform/startup_posix.cpp",
    "src/cli/cli_build.cpp",
    "src/protocol/base/app_paths.cpp",
)

USAGE_BEGIN_MARKER = "<!-- BEGIN generated cli usage -->"
USAGE_END_MARKER = "<!-- END generated cli usage -->"

FENCE_RE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")
ATX_HEADING_RE = re.compile(r"^\s{0,3}(#{1,6})[ \t]+(.*?)(?:[ \t]+#+)?[ \t]*$")
TABLE_SEP_RE = re.compile(r"^\|(?:\s*:?-+:?\s*\|)+$")
INLINE_CODE_RE = re.compile(r"(?<!`)`([^`\n]+)`(?!`)")
OPT_FLAG_RE = re.compile(r"(?<!\S)(--[a-z][a-z0-9-]*)(?=$|[\s=])")
DEMO_CMD_RE = re.compile(r"^caliper\s+demo\s+\[?([a-z][a-z0-9_-]*)\]?")
SESSION_CMD_SPACE_RE = re.compile(r"^caliper\s+([a-z][a-z0-9_]*)\s+([a-z][a-z0-9_]*)(?:\s|$)")
DOTTED_CMD_RE = re.compile(r"^([a-z][a-z0-9_]*)\.([a-z][a-z0-9_]*)$")
ENV_VAR_RE = re.compile(r"^CALIPER_[A-Z0-9_]+$")
ENV_GEN_CONST_RE = re.compile(
    r'\binline\s+constexpr\s+(?:const\s+char\s*\*|char)\s+(k[A-Za-z0-9_]+)(?:\[\])?\s*=\s*"(CALIPER_[A-Z0-9_]+)"\s*;'
)
FOR_INIT_RE = re.compile(r"\bfor\s*\([^{;]*:\s*\{([^}]+)\}\s*\)\s*\{")
C_STRING_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')

FILE_EXTENSIONS = frozenset(
    {"cmake", "cpp", "h", "hpp", "ini", "json", "md", "png", "py", "sh", "toml", "txt"}
)
SESSION_PLACEHOLDER_FLAGS = frozenset({"--name", "--no-name"})
EXPECTED_EXIT_CODES = frozenset({0, 1, 2})


class CliReferenceError(Exception):
    """Fatal configuration, missing-file, marker, or source-parse error (exit 2)."""


@dataclass(frozen=True)
class MarkdownSection:
    start_line: int
    lines: list[tuple[int, str]]


@dataclass(frozen=True)
class CliSourceFacts:
    usage_text: str
    top_level_options: frozenset[str]
    api_options: frozenset[str]
    api_port_default: int
    api_port_min: int
    api_port_max: int
    setup_options: frozenset[str]
    setup_features: tuple[str, ...]
    demo_subcommands: frozenset[str]
    demo_options: frozenset[str]
    demo_artifacts: frozenset[str]
    builtin_subcommands: frozenset[str]
    session_flags: frozenset[str]
    registered_commands: frozenset[str]
    windows_unavailable: frozenset[str]
    main_exit_codes: frozenset[int]
    registered_env: frozenset[str]
    cli_env_reads: dict[str, tuple[str, ...]]


def strip_cpp_comments(text: str) -> str:
    """Remove // and /* */ comments while preserving string and character literals."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == '"' or (ch == "'" and (i == 0 or not text[i - 1].isalnum())):
            quote = ch
            out.append(ch)
            i += 1
            while i < n:
                c = text[i]
                out.append(c)
                i += 1
                if c == "\\" and i < n:
                    out.append(text[i])
                    i += 1
                elif c == quote:
                    break
            continue
        if ch == "/" and i + 1 < n and text[i + 1] == "/":
            i += 2
            while i < n and text[i] != "\n":
                i += 1
            continue
        if ch == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                if text[i] == "\n":
                    out.append("\n")
                i += 1
            i = min(i + 2, n)
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def extract_balanced_braces(text: str, open_idx: int, rel: str, label: str) -> tuple[str, int]:
    """Return the substring inside balanced { ... } starting at open_idx and the closing index."""
    if open_idx >= len(text) or text[open_idx] != "{":
        raise CliReferenceError(f"{rel}: expected '{{' for {label}")
    depth = 0
    i = open_idx
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == '"' or (ch == "'" and (i == 0 or not text[i - 1].isalnum())):
            quote = ch
            i += 1
            while i < n:
                c = text[i]
                i += 1
                if c == "\\" and i < n:
                    i += 1
                elif c == quote:
                    break
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return text[open_idx + 1 : i], i
        i += 1
    raise CliReferenceError(f"{rel}: unclosed '{{' in {label}")


def extract_cpp_function_body(text: str, signature_pattern: str, rel: str, label: str) -> str:
    """Locate a C++ function signature ending in '{' and return its balanced body."""
    match = re.search(signature_pattern, text)
    if not match:
        raise CliReferenceError(f"{rel}: could not locate {label}")
    body, _ = extract_balanced_braces(text, match.end() - 1, rel, label)
    return body


def unescape_c_string(raw: str) -> str:
    """Decode standard escape sequences in a C++ narrow string literal."""
    escapes = {"n": "\n", "r": "\r", "t": "\t", "\\": "\\", '"': '"', "'": "'"}
    out: list[str] = []
    i = 0
    n = len(raw)
    while i < n:
        if raw[i] == "\\" and i + 1 < n:
            out.append(escapes.get(raw[i + 1], raw[i + 1]))
            i += 2
        else:
            out.append(raw[i])
            i += 1
    return "".join(out)


def parse_usage_text(cli_h: str) -> str:
    """Extract concatenated C string literals from usage_text() in src/cli/cli.h."""
    stripped = strip_cpp_comments(cli_h)
    body = extract_cpp_function_body(
        stripped,
        r"\binline\s+const\s+char\s*\*\s*usage_text\s*\(\s*\)\s*\{",
        CLI_H_REL,
        "usage_text()",
    )
    filtered_lines = [line for line in body.splitlines() if not line.lstrip().startswith("#")]
    cleaned = "\n".join(filtered_lines)
    ret_match = re.search(r"\breturn\b", cleaned)
    if not ret_match:
        raise CliReferenceError(f"{CLI_H_REL}: usage_text() has no return statement")

    parts: list[str] = []
    i = ret_match.end()
    n = len(cleaned)
    while i < n:
        ch = cleaned[i]
        if ch.isspace():
            i += 1
            continue
        if ch == ";":
            break
        if ch == '"':
            j = i + 1
            while j < n:
                c = cleaned[j]
                if c == "\\" and j + 1 < n:
                    j += 2
                    continue
                if c == '"':
                    break
                j += 1
            if j >= n or cleaned[j] != '"':
                raise CliReferenceError(f"{CLI_H_REL}: unterminated string literal in usage_text()")
            parts.append(unescape_c_string(cleaned[i + 1 : j]))
            i = j + 1
            continue
        raise CliReferenceError(f"{CLI_H_REL}: unexpected token in usage_text() return statement")

    usage = "".join(parts)
    if not usage:
        raise CliReferenceError(f"{CLI_H_REL}: usage_text() returned empty text")
    return usage


def render_usage_block(usage: str) -> str:
    """Render the extracted usage string inside a fenced text block."""
    content = usage if usage.endswith("\n") else usage + "\n"
    return f"```text\n{content}```\n"


def replace_marked_block(existing: str, begin: str, end: str, body: str, rel: str) -> str:
    """Replace text between begin + newline and end, enforcing single ordered markers."""
    begin_count = existing.count(begin)
    end_count = existing.count(end)
    if begin_count == 0 or end_count == 0:
        raise CliReferenceError(f"{rel}: missing markers {begin!r} ... {end!r}")
    if begin_count > 1 or end_count > 1:
        raise CliReferenceError(f"{rel}: duplicated markers {begin!r} ... {end!r}")

    begin_idx = existing.index(begin)
    end_idx = existing.index(end)
    if end_idx < begin_idx:
        raise CliReferenceError(f"{rel}: markers out of order {begin!r} ... {end!r}")

    after_begin = begin_idx + len(begin)
    if (
        after_begin >= len(existing)
        or existing[after_begin] != "\n"
        or end_idx < after_begin + 1
        or existing[end_idx - 1] != "\n"
    ):
        raise CliReferenceError(f"{rel}: requires a newline after {begin!r} and before {end!r}")

    return existing[: after_begin + 1] + body + existing[end_idx:]


def parse_cli_h_options(
    cli_h: str,
) -> tuple[
    frozenset[str],
    frozenset[str],
    int,
    int,
    frozenset[str],
    frozenset[str],
    frozenset[str],
    frozenset[str],
]:
    """Parse accepted options, port bounds, subcommands, and demo actions from src/cli/cli.h."""
    stripped = strip_cpp_comments(cli_h)
    parse_body = extract_cpp_function_body(
        stripped,
        r"\binline\s+CommandLine\s+parse_command_line\s*\([^)]*\)\s*\{",
        CLI_H_REL,
        "parse_command_line()",
    )

    shot_only: set[str] = set()
    serve_only: set[str] = set()
    setup_only: set[str] = set()
    demo_only: set[str] = set()

    for match in FOR_INIT_RE.finditer(parse_body):
        opts = set(re.findall(r'"(--[a-z][a-z0-9-]*)"', match.group(1)))
        loop_body, _ = extract_balanced_braces(parse_body, match.end() - 1, CLI_H_REL, "option loop")
        if "shot_options.push_back" in loop_body:
            shot_only |= opts
        elif "serve_options.push_back" in loop_body:
            serve_only |= opts
        elif "setup_options.push_back" in loop_body:
            setup_only |= opts
        elif "demo_options.push_back" in loop_body:
            demo_only |= opts

    setup_opts = set(setup_only)
    demo_opts = set(demo_only)
    if re.search(r'\barg\s*==\s*"--json"', parse_body):
        if "cl.setup_json = true" in parse_body:
            setup_opts.add("--json")
        if "cl.demo_json = true" in parse_body:
            demo_opts.add("--json")

    direct_opts = set(re.findall(r'\barg\s*==\s*"(--[a-z][a-z0-9-]*)"', parse_body))
    direct_opts |= set(
        re.findall(r'\bconst\s+std::string\s+[A-Za-z0-9_]+\s*=\s*"(--[a-z][a-z0-9-]*)"', parse_body)
    )
    excluded = {"--help", "--json"} | shot_only | serve_only | setup_only | demo_only
    top_level_opts = direct_opts - excluded
    if not top_level_opts:
        raise CliReferenceError(f"{CLI_H_REL}: no top-level Caliper CLI options parsed")

    api_opts = {opt for opt in top_level_opts if opt.startswith("--api")}
    for opt in top_level_opts:
        if f"{opt} needs --api" in parse_body:
            api_opts.add(opt)

    bounds_match = re.search(
        r"cl\.api_port\s*=\s*cli_detail::parse_count\s*\([^,]+,\s*(\d+)\s*,\s*(\d+)\s*\)",
        parse_body,
    )
    if not bounds_match:
        raise CliReferenceError(f"{CLI_H_REL}: could not parse --api-port bounds")
    port_min = int(bounds_match.group(1))
    port_max = int(bounds_match.group(2))

    demo_case_match = re.search(r"\bcase\s+C::Demo\s*:(.*?)\bbreak\s*;", parse_body, re.DOTALL)
    if not demo_case_match:
        raise CliReferenceError(f"{CLI_H_REL}: could not locate case C::Demo")
    demo_subcmds = frozenset(re.findall(r'cl\.operands\[0\]\s*==\s*"([a-z][a-z0-9_-]*)"', demo_case_match.group(1)))
    if not demo_subcmds:
        raise CliReferenceError(f"{CLI_H_REL}: no demo subcommands parsed")

    builtin_subcmds = frozenset(re.findall(r'\barg\s*==\s*"([a-z][a-z0-9_-]*)"', parse_body))
    if not setup_opts:
        raise CliReferenceError(f"{CLI_H_REL}: no setup options parsed")
    if not demo_opts:
        raise CliReferenceError(f"{CLI_H_REL}: no demo options parsed")

    return (
        frozenset(top_level_opts),
        frozenset(api_opts),
        port_min,
        port_max,
        frozenset(setup_opts),
        demo_subcmds,
        frozenset(demo_opts),
        builtin_subcmds,
    )


def parse_api_default_port(api_server_h: str) -> int:
    """Parse kDefaultPort from src/app/api/api_server.h."""
    stripped = strip_cpp_comments(api_server_h)
    match = re.search(r"\bconstexpr\s+[A-Za-z0-9_:]+\s+kDefaultPort\s*=\s*(\d+)\s*;", stripped)
    if not match:
        raise CliReferenceError(f"{API_SERVER_H_REL}: could not parse kDefaultPort")
    return int(match.group(1))


def parse_windows_unavailable(cli_h: str) -> frozenset[str]:
    """Parse refused subcommands and flags from windows_unavailable() in src/cli/cli.h."""
    stripped = strip_cpp_comments(cli_h)
    body = extract_cpp_function_body(
        stripped,
        r"\binline\s+const\s+char\s*\*\s*windows_unavailable\s*\([^)]*\)\s*\{",
        CLI_H_REL,
        "windows_unavailable()",
    )
    refused: set[str] = set()
    for m in C_STRING_RE.finditer(body):
        lit = unescape_c_string(m.group(1))
        if re.fullmatch(r"caliper\s+[a-z][a-z0-9_-]*", lit):
            refused.add(lit)
        for flag in re.findall(r"\((--[a-z][a-z0-9-]*)\)", lit):
            refused.add(flag)
    if not refused:
        raise CliReferenceError(f"{CLI_H_REL}: no refused entries parsed from windows_unavailable()")
    return frozenset(refused)


def parse_setup_features(cli_setup_cpp: str) -> tuple[str, ...]:
    """Parse feature IDs from setup_features() kFeatures in src/cli/cli_setup.cpp."""
    stripped = strip_cpp_comments(cli_setup_cpp)
    body = extract_cpp_function_body(
        stripped,
        r"const\s+std::vector<SetupFeatureSpec>&\s+setup_features\s*\(\s*\)\s*\{",
        CLI_SETUP_CPP_REL,
        "setup_features()",
    )
    arr_match = re.search(r"\bkFeatures\s*=\s*\{", body)
    if not arr_match:
        raise CliReferenceError(f"{CLI_SETUP_CPP_REL}: could not locate kFeatures initializer")
    arr_body, _ = extract_balanced_braces(body, arr_match.end() - 1, CLI_SETUP_CPP_REL, "kFeatures")

    features: list[str] = []
    depth = 0
    entry_start = -1
    i = 0
    n = len(arr_body)
    while i < n:
        ch = arr_body[i]
        if ch == '"' or (ch == "'" and (i == 0 or not arr_body[i - 1].isalnum())):
            quote = ch
            i += 1
            while i < n:
                c = arr_body[i]
                i += 1
                if c == "\\" and i < n:
                    i += 1
                elif c == quote:
                    break
            continue
        if ch == "{":
            if depth == 0:
                entry_start = i
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0 and entry_start >= 0:
                entry = arr_body[entry_start + 1 : i]
                first_str = C_STRING_RE.search(entry)
                if first_str:
                    features.append(unescape_c_string(first_str.group(1)))
                entry_start = -1
        i += 1

    if not features:
        raise CliReferenceError(f"{CLI_SETUP_CPP_REL}: no setup features parsed from kFeatures")
    return tuple(features)


def parse_demo_artifacts(cli_demo_cpp: str) -> frozenset[str]:
    """Parse demo folder layout artifacts from write_demo_env_and_receipt() in src/cli/cli_demo.cpp."""
    stripped = strip_cpp_comments(cli_demo_cpp)
    body = extract_cpp_function_body(
        stripped,
        r"\bbool\s+write_demo_env_and_receipt\s*\([^)]*\)\s*\{",
        CLI_DEMO_CPP_REL,
        "write_demo_env_and_receipt()",
    )
    artifacts: set[str] = set()
    for match in re.finditer(r'\bdemo_dir\s*((?:/\s*"[^"]+"\s*)+)', body):
        segments = re.findall(r'"([^"]+)"', match.group(1))
        if segments:
            artifacts.add("/".join(segments))
    if not artifacts:
        raise CliReferenceError(f"{CLI_DEMO_CPP_REL}: no demo layout artifacts parsed")
    return frozenset(artifacts)


def parse_session_flags(cli_commands_cpp: str) -> frozenset[str]:
    """Parse session-command flags handled in src/cli/cli_commands.cpp."""
    stripped = strip_cpp_comments(cli_commands_cpp)
    flags = frozenset(re.findall(r'\b(?:flag|words\[\d+\])\s*==\s*"(--[a-z][a-z0-9-]*)"', stripped))
    if not flags:
        raise CliReferenceError(f"{CLI_COMMANDS_CPP_REL}: no session flags parsed")
    return flags


def parse_registered_commands(commands_toml: str) -> frozenset[str]:
    """Parse active command names from registry/commands.toml."""
    try:
        data = tomllib.loads(commands_toml)
    except tomllib.TOMLDecodeError as exc:
        raise CliReferenceError(f"{COMMANDS_TOML_REL}: invalid TOML: {exc}") from exc
    rows = data.get("commands")
    if not isinstance(rows, list) or not rows:
        raise CliReferenceError(f"{COMMANDS_TOML_REL}: missing [[commands]] entries")
    names = frozenset(
        row["name"]
        for row in rows
        if isinstance(row, dict) and isinstance(row.get("name"), str)
    )
    if not names:
        raise CliReferenceError(f"{COMMANDS_TOML_REL}: no command names parsed")
    return names


def parse_registered_env(env_toml: str) -> frozenset[str]:
    """Parse active environment variable names from registry/env.toml."""
    try:
        data = tomllib.loads(env_toml)
    except tomllib.TOMLDecodeError as exc:
        raise CliReferenceError(f"{ENV_TOML_REL}: invalid TOML: {exc}") from exc
    entries = data.get("entries")
    if not isinstance(entries, dict) or not entries:
        raise CliReferenceError(f"{ENV_TOML_REL}: missing [entries] table")
    names = frozenset(
        name
        for name, entry in entries.items()
        if isinstance(name, str) and isinstance(entry, dict) and entry.get("status", "active") == "active"
    )
    if not names:
        raise CliReferenceError(f"{ENV_TOML_REL}: no active environment variables parsed")
    return names


def parse_env_gen_h(env_gen_h: str) -> dict[str, str]:
    """Map caliper_env::k* constant names to CALIPER_* strings from src/protocol/env_gen.h."""
    stripped = strip_cpp_comments(env_gen_h)
    mapping = {m.group(1): m.group(2) for m in ENV_GEN_CONST_RE.finditer(stripped)}
    if not mapping:
        raise CliReferenceError(f"{ENV_GEN_H_REL}: no caliper_env constants parsed")
    return mapping


def parse_getenv_calls(cpp_text: str, env_consts: dict[str, str], rel: str) -> set[str]:
    """Extract CALIPER_* environment variables read via std::getenv() in a C++ file."""
    stripped = strip_cpp_comments(cpp_text)
    found: set[str] = set()
    for const_name in re.findall(r"\bstd::getenv\s*\(\s*caliper_env::(k[A-Za-z0-9_]+)\s*\)", stripped):
        if const_name not in env_consts:
            raise CliReferenceError(f"{rel}: unresolved caliper_env::{const_name} (not in {ENV_GEN_H_REL})")
        found.add(env_consts[const_name])
    for literal in re.findall(r'\bstd::getenv\s*\(\s*"(CALIPER_[A-Z0-9_]+)"\s*\)', stripped):
        found.add(literal)
    return found


def parse_main_exit_codes(main_cpp: str) -> frozenset[int]:
    """Parse integer return codes directly returned by main() in src/app/main.cpp."""
    stripped = strip_cpp_comments(main_cpp)
    body = extract_cpp_function_body(
        stripped,
        r"\bint\s+main\s*\([^)]*\)\s*\{",
        MAIN_CPP_REL,
        "main()",
    )
    codes = frozenset(int(code) for code in re.findall(r"\breturn\s+(\d+)\s*;", body))
    if not codes:
        raise CliReferenceError(f"{MAIN_CPP_REL}: no integer return codes parsed from main()")
    return codes


def load_source_facts(root: pathlib.Path) -> CliSourceFacts:
    """Read and parse every source file bound to docs/reference/cli.md."""
    if not root.is_dir():
        raise CliReferenceError(f"{root}: root path is not a directory")

    required_rels = (
        CLI_DOC_REL,
        CLI_H_REL,
        CLI_SETUP_CPP_REL,
        CLI_DEMO_CPP_REL,
        CLI_COMMANDS_CPP_REL,
        MAIN_CPP_REL,
        API_SERVER_H_REL,
        ENV_GEN_H_REL,
        COMMANDS_TOML_REL,
        ENV_TOML_REL,
    )
    for rel in required_rels:
        if not (root / rel).is_file():
            raise CliReferenceError(f"{rel}: required file does not exist")

    cli_h = (root / CLI_H_REL).read_text(encoding="utf-8")
    cli_setup_cpp = (root / CLI_SETUP_CPP_REL).read_text(encoding="utf-8")
    cli_demo_cpp = (root / CLI_DEMO_CPP_REL).read_text(encoding="utf-8")
    cli_commands_cpp = (root / CLI_COMMANDS_CPP_REL).read_text(encoding="utf-8")
    main_cpp = (root / MAIN_CPP_REL).read_text(encoding="utf-8")
    api_server_h = (root / API_SERVER_H_REL).read_text(encoding="utf-8")
    env_gen_h = (root / ENV_GEN_H_REL).read_text(encoding="utf-8")
    commands_toml = (root / COMMANDS_TOML_REL).read_text(encoding="utf-8")
    env_toml = (root / ENV_TOML_REL).read_text(encoding="utf-8")

    usage = parse_usage_text(cli_h)
    (
        top_level_opts,
        api_opts,
        port_min,
        port_max,
        setup_opts,
        demo_subcmds,
        demo_opts,
        builtin_subcmds,
    ) = parse_cli_h_options(cli_h)
    api_port_default = parse_api_default_port(api_server_h)
    windows_refused = parse_windows_unavailable(cli_h)
    setup_features = parse_setup_features(cli_setup_cpp)
    demo_artifacts = parse_demo_artifacts(cli_demo_cpp)
    session_flags = parse_session_flags(cli_commands_cpp)
    registered_commands = parse_registered_commands(commands_toml)
    registered_env = parse_registered_env(env_toml)
    env_consts = parse_env_gen_h(env_gen_h)
    main_exit_codes = parse_main_exit_codes(main_cpp)

    env_reads: dict[str, list[str]] = {}
    env_sources: list[tuple[str, str]] = [
        (MAIN_CPP_REL, main_cpp),
        (CLI_DEMO_CPP_REL, cli_demo_cpp),
    ]
    for opt_rel in OPTIONAL_ENV_SOURCE_RELS:
        opt_path = root / opt_rel
        if opt_path.is_file():
            env_sources.append((opt_rel, opt_path.read_text(encoding="utf-8")))
    for src_rel, src_text in env_sources:
        for var in sorted(parse_getenv_calls(src_text, env_consts, src_rel)):
            env_reads.setdefault(var, []).append(src_rel)

    return CliSourceFacts(
        usage_text=usage,
        top_level_options=top_level_opts,
        api_options=api_opts,
        api_port_default=api_port_default,
        api_port_min=port_min,
        api_port_max=port_max,
        setup_options=setup_opts,
        setup_features=setup_features,
        demo_subcommands=demo_subcmds,
        demo_options=demo_opts,
        demo_artifacts=demo_artifacts,
        builtin_subcommands=builtin_subcmds,
        session_flags=session_flags,
        registered_commands=registered_commands,
        windows_unavailable=windows_refused,
        main_exit_codes=main_exit_codes,
        registered_env=registered_env,
        cli_env_reads={var: tuple(rels) for var, rels in env_reads.items()},
    )


def extract_section(doc_text: str, heading_title: str) -> MarkdownSection | None:
    """Return the Markdown section matching heading_title with 1-indexed line numbers."""
    lines = doc_text.splitlines()
    fence: str | None = None
    found_level = 0
    start_line = 0
    collected: list[tuple[int, str]] = []
    in_section = False

    for idx, line in enumerate(lines, 1):
        fence_match = FENCE_RE.match(line)
        if fence_match:
            marker_char = fence_match.group(1)[0]
            if fence is None:
                fence = marker_char
            elif line.lstrip().startswith(fence * 3):
                fence = None
            if in_section:
                collected.append((idx, line))
            continue

        if fence is None:
            heading_match = ATX_HEADING_RE.match(line)
            if heading_match:
                level = len(heading_match.group(1))
                title = heading_match.group(2).strip()
                if in_section:
                    if level <= found_level:
                        break
                elif title == heading_title:
                    in_section = True
                    found_level = level
                    start_line = idx
                    continue

        if in_section:
            collected.append((idx, line))

    if not in_section:
        return None
    return MarkdownSection(start_line=start_line, lines=collected)


def lines_outside_fences(lines: list[tuple[int, str]]) -> list[tuple[int, str]]:
    """Filter section lines to exclude fenced code blocks."""
    out: list[tuple[int, str]] = []
    fence: str | None = None
    for line_no, line in lines:
        fence_match = FENCE_RE.match(line)
        if fence_match:
            marker_char = fence_match.group(1)[0]
            if fence is None:
                fence = marker_char
            elif line.lstrip().startswith(fence * 3):
                fence = None
            continue
        if fence is None:
            out.append((line_no, line))
    return out


def split_table_row(line: str) -> list[str]:
    """Split a Markdown table row into stripped cell strings."""
    inner = line.strip()
    if inner.startswith("|"):
        inner = inner[1:]
    if inner.endswith("|"):
        inner = inner[:-1]
    return [cell.strip() for cell in re.split(r"(?<!\\)\|", inner)]


def parse_markdown_tables(
    lines: list[tuple[int, str]],
) -> list[tuple[int, list[str], list[tuple[int, list[str]]]]]:
    """Parse all pipe tables outside fenced code blocks in a section."""
    plain = lines_outside_fences(lines)
    tables: list[tuple[int, list[str], list[tuple[int, list[str]]]]] = []
    i = 0
    n = len(plain)
    while i + 1 < n:
        line_no, line = plain[i]
        next_line = plain[i + 1][1].strip()
        stripped = line.strip()
        if stripped.startswith("|") and stripped.endswith("|") and TABLE_SEP_RE.fullmatch(next_line):
            header = split_table_row(stripped)
            rows: list[tuple[int, list[str]]] = []
            j = i + 2
            while j < n:
                row_no, row_text = plain[j]
                row_stripped = row_text.strip()
                if not (row_stripped.startswith("|") and row_stripped.endswith("|")):
                    break
                rows.append((row_no, split_table_row(row_stripped)))
                j += 1
            tables.append((line_no, header, rows))
            i = j
            continue
        i += 1
    return tables


def first_option_flag(cell: str) -> str | None:
    """Return the first --option flag inside inline code of a table cell."""
    for match in INLINE_CODE_RE.finditer(cell):
        flag_match = OPT_FLAG_RE.search(match.group(1).strip())
        if flag_match:
            return flag_match.group(1)
    return None


def first_paragraph_first_sentence(lines: list[tuple[int, str]]) -> tuple[int, str] | None:
    """Return (start_line, first_sentence) of the first paragraph in a section."""
    plain = lines_outside_fences(lines)
    para_lines: list[tuple[int, str]] = []
    for line_no, line in plain:
        stripped = line.strip()
        if not stripped:
            if para_lines:
                break
            continue
        para_lines.append((line_no, stripped))
    if not para_lines:
        return None
    joined = " ".join(text for _, text in para_lines)
    in_code = False
    for idx, ch in enumerate(joined):
        if ch == "`":
            in_code = not in_code
        elif ch == "." and not in_code:
            return para_lines[0][0], joined[: idx + 1]
    return para_lines[0][0], joined


def check_startup_and_api(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate startup options, Caliper API options table, and --api-port bounds/default."""
    problems: list[str] = []
    startup = extract_section(doc_text, "App Startup")
    if startup is None:
        return [f"{CLI_DOC_REL}:1: missing section `## App Startup`"]

    documented_startup_opts: dict[str, int] = {}
    for line_no, line in lines_outside_fences(startup.lines):
        for cm in INLINE_CODE_RE.finditer(line):
            code = cm.group(1).strip()
            if code.startswith("caliper serve "):
                continue
            for flag in OPT_FLAG_RE.findall(code):
                if flag == "--help":
                    continue
                documented_startup_opts.setdefault(flag, line_no)

    for opt in sorted(facts.top_level_options - set(documented_startup_opts)):
        problems.append(
            f"{CLI_DOC_REL}:{startup.start_line}: undocumented top-level option `{opt}` from {CLI_H_REL}"
        )
    for opt in sorted(set(documented_startup_opts) - facts.top_level_options):
        problems.append(
            f"{CLI_DOC_REL}:{documented_startup_opts[opt]}: option `{opt}` in App Startup is not a top-level option in {CLI_H_REL}"
        )

    api_section = extract_section(doc_text, "Caliper API")
    if api_section is None:
        problems.append(f"{CLI_DOC_REL}:{startup.start_line}: missing subsection `### Caliper API`")
        return problems

    tables = parse_markdown_tables(api_section.lines)
    opt_table = next((t for t in tables if t[1] and t[1][0] == "Option"), None)
    if opt_table is None:
        problems.append(f"{CLI_DOC_REL}:{api_section.start_line}: missing Option table in Caliper API")
        return problems

    table_line, _, rows = opt_table
    doc_api_opts: dict[str, tuple[int, str]] = {}
    for row_no, cells in rows:
        flag = first_option_flag(cells[0]) if cells else None
        if flag is None:
            problems.append(f"{CLI_DOC_REL}:{row_no}: could not read option name in Caliper API table")
            continue
        if flag in doc_api_opts:
            problems.append(f"{CLI_DOC_REL}:{row_no}: duplicate option `{flag}` in Caliper API table")
            continue
        meaning = cells[1] if len(cells) > 1 else ""
        doc_api_opts[flag] = (row_no, meaning)

    for opt in sorted(facts.api_options - set(doc_api_opts)):
        problems.append(
            f"{CLI_DOC_REL}:{table_line}: missing Caliper API option `{opt}` from {CLI_H_REL}"
        )
    for opt in sorted(set(doc_api_opts) - facts.api_options):
        problems.append(
            f"{CLI_DOC_REL}:{doc_api_opts[opt][0]}: Caliper API option `{opt}` is not accepted in {CLI_H_REL}"
        )

    if "--api-port" in doc_api_opts:
        port_line, port_meaning = doc_api_opts["--api-port"]
        if not re.search(rf"\bfrom\s+{facts.api_port_min}\s+to\s+{facts.api_port_max}\b", port_meaning):
            problems.append(
                f"{CLI_DOC_REL}:{port_line}: `--api-port` bounds do not match {facts.api_port_min} to {facts.api_port_max} in {CLI_H_REL}"
            )
        if not re.search(rf"\bdefault\s+is\s+{facts.api_port_default}\b", port_meaning):
            problems.append(
                f"{CLI_DOC_REL}:{port_line}: `--api-port` default does not match {facts.api_port_default} in {API_SERVER_H_REL}"
            )

    return problems


def check_setup_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate caliper setup options table and feature catalog."""
    problems: list[str] = []
    section = extract_section(doc_text, "`caliper setup`")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing subsection `### `caliper setup``"]

    tables = parse_markdown_tables(section.lines)
    opt_table = next((t for t in tables if t[1] and t[1][0] == "Option"), None)
    if opt_table is None:
        problems.append(f"{CLI_DOC_REL}:{section.start_line}: missing Option table in `caliper setup`")
    else:
        table_line, _, rows = opt_table
        doc_opts: dict[str, int] = {}
        for row_no, cells in rows:
            flag = first_option_flag(cells[0]) if cells else None
            if flag is None:
                problems.append(f"{CLI_DOC_REL}:{row_no}: could not read option name in `caliper setup` table")
                continue
            doc_opts[flag] = row_no
        for opt in sorted(facts.setup_options - set(doc_opts)):
            problems.append(
                f"{CLI_DOC_REL}:{table_line}: missing `caliper setup` option `{opt}` from {CLI_H_REL}"
            )
        for opt in sorted(set(doc_opts) - facts.setup_options):
            problems.append(
                f"{CLI_DOC_REL}:{doc_opts[opt]}: `caliper setup` option `{opt}` is not accepted in {CLI_H_REL}"
            )

    feat_line = section.start_line
    doc_features: list[str] | None = None
    for line_no, line in lines_outside_fences(section.lines):
        match = re.search(r"\bfeature names\s*\(([^)]+)\)", line)
        if match:
            feat_line = line_no
            doc_features = [m.group(1).strip() for m in INLINE_CODE_RE.finditer(match.group(1))]
            break

    if doc_features is None:
        problems.append(
            f"{CLI_DOC_REL}:{section.start_line}: missing `feature names (...)` list in `caliper setup`"
        )
    else:
        expected_set = set(facts.setup_features)
        doc_set = set(doc_features)
        for feat in sorted(expected_set - doc_set):
            problems.append(
                f"{CLI_DOC_REL}:{feat_line}: missing `caliper setup` feature `{feat}` from {CLI_SETUP_CPP_REL}"
            )
        for feat in sorted(doc_set - expected_set):
            problems.append(
                f"{CLI_DOC_REL}:{feat_line}: unknown `caliper setup` feature `{feat}` not in {CLI_SETUP_CPP_REL}"
            )

    return problems


def check_demo_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate caliper demo subcommands, options, and folder layout artifacts."""
    problems: list[str] = []
    section = extract_section(doc_text, "`caliper demo`")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing subsection `### `caliper demo``"]

    tables = parse_markdown_tables(section.lines)
    cmd_table = next((t for t in tables if t[1] and t[1][0] == "Command"), None)
    if cmd_table is None:
        problems.append(f"{CLI_DOC_REL}:{section.start_line}: missing Command table in `caliper demo`")
    else:
        table_line, _, rows = cmd_table
        doc_subcmds: dict[str, int] = {}
        for row_no, cells in rows:
            matched_sub: str | None = None
            if cells:
                for cm in INLINE_CODE_RE.finditer(cells[0]):
                    dm = DEMO_CMD_RE.match(cm.group(1).strip())
                    if dm:
                        matched_sub = dm.group(1)
                        break
            if matched_sub is None:
                problems.append(f"{CLI_DOC_REL}:{row_no}: could not read demo subcommand in Command table")
                continue
            doc_subcmds[matched_sub] = row_no
        for sub in sorted(facts.demo_subcommands - set(doc_subcmds)):
            problems.append(
                f"{CLI_DOC_REL}:{table_line}: missing `caliper demo` subcommand `{sub}` from {CLI_H_REL}"
            )
        for sub in sorted(set(doc_subcmds) - facts.demo_subcommands):
            problems.append(
                f"{CLI_DOC_REL}:{doc_subcmds[sub]}: `caliper demo` subcommand `{sub}` is not accepted in {CLI_H_REL}"
            )

    opt_table = next((t for t in tables if t[1] and t[1][0] == "Option"), None)
    if opt_table is None:
        problems.append(f"{CLI_DOC_REL}:{section.start_line}: missing Option table in `caliper demo`")
    else:
        table_line, _, rows = opt_table
        doc_opts: dict[str, int] = {}
        for row_no, cells in rows:
            flag = first_option_flag(cells[0]) if cells else None
            if flag is None:
                problems.append(f"{CLI_DOC_REL}:{row_no}: could not read option name in `caliper demo` table")
                continue
            doc_opts[flag] = row_no
        for opt in sorted(facts.demo_options - set(doc_opts)):
            problems.append(
                f"{CLI_DOC_REL}:{table_line}: missing `caliper demo` option `{opt}` from {CLI_H_REL}"
            )
        for opt in sorted(set(doc_opts) - facts.demo_options):
            problems.append(
                f"{CLI_DOC_REL}:{doc_opts[opt]}: `caliper demo` option `{opt}` is not accepted in {CLI_H_REL}"
            )

    doc_tokens: set[str] = set()
    for _, line in lines_outside_fences(section.lines):
        for cm in INLINE_CODE_RE.finditer(line):
            doc_tokens.add(cm.group(1).strip().rstrip("/"))

    for artifact in sorted(facts.demo_artifacts - doc_tokens):
        problems.append(
            f"{CLI_DOC_REL}:{section.start_line}: missing `caliper demo` layout artifact `{artifact}` from {CLI_DEMO_CPP_REL}"
        )

    return problems


def check_session_commands_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate Session Commands flags and command examples."""
    problems: list[str] = []
    section = extract_section(doc_text, "Session Commands")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing section `## Session Commands`"]

    doc_flags: dict[str, int] = {}
    for line_no, line in lines_outside_fences(section.lines):
        for cm in INLINE_CODE_RE.finditer(line):
            code = cm.group(1).strip()
            for flag in OPT_FLAG_RE.findall(code):
                if flag in SESSION_PLACEHOLDER_FLAGS:
                    continue
                doc_flags.setdefault(flag, line_no)

            space_match = SESSION_CMD_SPACE_RE.match(code)
            if space_match:
                group, verb = space_match.group(1), space_match.group(2)
                if group not in facts.builtin_subcommands:
                    cmd_name = f"{group}.{verb}"
                    if cmd_name not in facts.registered_commands:
                        problems.append(
                            f"{CLI_DOC_REL}:{line_no}: session command example `caliper {group} {verb}` is not in {COMMANDS_TOML_REL}"
                        )
                continue

            dot_match = DOTTED_CMD_RE.match(code)
            if dot_match:
                rhs = dot_match.group(2)
                if rhs not in FILE_EXTENSIONS and code not in facts.registered_commands:
                    problems.append(
                        f"{CLI_DOC_REL}:{line_no}: command example `{code}` is not in {COMMANDS_TOML_REL}"
                    )

    for flag in sorted(facts.session_flags - set(doc_flags)):
        problems.append(
            f"{CLI_DOC_REL}:{section.start_line}: missing Session Commands flag `{flag}` from {CLI_COMMANDS_CPP_REL}"
        )
    for flag in sorted(set(doc_flags) - facts.session_flags):
        problems.append(
            f"{CLI_DOC_REL}:{doc_flags[flag]}: Session Commands flag `{flag}` is not handled in {CLI_COMMANDS_CPP_REL}"
        )

    return problems


def check_exit_codes_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate that Exit Codes documents the exact exit code set {0, 1, 2}."""
    problems: list[str] = []
    section = extract_section(doc_text, "Exit Codes")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing section `## Exit Codes`"]

    tables = parse_markdown_tables(section.lines)
    code_table = next((t for t in tables if t[1] and t[1][0] == "Code"), None)
    if code_table is None:
        return [f"{CLI_DOC_REL}:{section.start_line}: missing Code table in Exit Codes"]

    table_line, _, rows = code_table
    doc_codes: set[int] = set()
    for row_no, cells in rows:
        raw = cells[0].strip().strip("`") if cells else ""
        if not raw.isdigit():
            problems.append(f"{CLI_DOC_REL}:{row_no}: non-integer exit code `{raw}` in Exit Codes table")
            continue
        code = int(raw)
        if code in doc_codes:
            problems.append(f"{CLI_DOC_REL}:{row_no}: duplicate exit code `{code}` in Exit Codes table")
        doc_codes.add(code)

    expected = EXPECTED_EXIT_CODES | facts.main_exit_codes
    if doc_codes != expected:
        problems.append(
            f"{CLI_DOC_REL}:{table_line}: Exit Codes table documents {sorted(doc_codes)}, expected {sorted(expected)}"
        )

    return problems


def check_windows_limits_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate that Windows Limits names the exact refused set from windows_unavailable()."""
    section = extract_section(doc_text, "Windows Limits")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing section `## Windows Limits`"]

    first = first_paragraph_first_sentence(section.lines)
    if first is None:
        return [f"{CLI_DOC_REL}:{section.start_line}: Windows Limits section is empty"]

    sentence_line, sentence = first
    doc_refused = frozenset(cm.group(1).strip() for cm in INLINE_CODE_RE.finditer(sentence))
    problems: list[str] = []
    for item in sorted(facts.windows_unavailable - doc_refused):
        problems.append(
            f"{CLI_DOC_REL}:{sentence_line}: Windows Limits omits `{item}` refused by windows_unavailable() in {CLI_H_REL}"
        )
    for item in sorted(doc_refused - facts.windows_unavailable):
        problems.append(
            f"{CLI_DOC_REL}:{sentence_line}: Windows Limits lists `{item}` which is not refused by windows_unavailable() in {CLI_H_REL}"
        )
    return problems


def check_environment_variables_section(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Validate Environment Variables table against registry/env.toml and CLI std::getenv reads."""
    problems: list[str] = []
    section = extract_section(doc_text, "Environment Variables")
    if section is None:
        return [f"{CLI_DOC_REL}:1: missing section `## Environment Variables`"]

    tables = parse_markdown_tables(section.lines)
    env_table = next((t for t in tables if t[1] and t[1][0] == "Variable"), None)
    if env_table is None:
        return [f"{CLI_DOC_REL}:{section.start_line}: missing Variable table in Environment Variables"]

    table_line, _, rows = env_table
    doc_vars: dict[str, int] = {}
    for row_no, cells in rows:
        if not cells:
            continue
        row_vars = [cm.group(1).strip() for cm in INLINE_CODE_RE.finditer(cells[0])]
        if not row_vars:
            problems.append(
                f"{CLI_DOC_REL}:{row_no}: no environment variable found in Variable column"
            )
            continue
        for var in row_vars:
            if not ENV_VAR_RE.fullmatch(var):
                problems.append(
                    f"{CLI_DOC_REL}:{row_no}: invalid environment variable name `{var}`"
                )
                continue
            if var in doc_vars:
                problems.append(
                    f"{CLI_DOC_REL}:{row_no}: duplicate environment variable `{var}`"
                )
                continue
            doc_vars[var] = row_no
            if var not in facts.registered_env:
                problems.append(
                    f"{CLI_DOC_REL}:{row_no}: environment variable `{var}` is not an active entry in {ENV_TOML_REL}"
                )

    for var in sorted(set(facts.cli_env_reads) - set(doc_vars)):
        sources = ", ".join(facts.cli_env_reads[var])
        problems.append(
            f"{CLI_DOC_REL}:{table_line}: missing Caliper CLI environment variable `{var}` (read in {sources})"
        )

    return problems


def validate_cli_doc(doc_text: str, facts: CliSourceFacts) -> list[str]:
    """Run all bound source-truth checks against docs/reference/cli.md."""
    problems: list[str] = []
    problems.extend(check_startup_and_api(doc_text, facts))
    problems.extend(check_setup_section(doc_text, facts))
    problems.extend(check_demo_section(doc_text, facts))
    problems.extend(check_session_commands_section(doc_text, facts))
    problems.extend(check_exit_codes_section(doc_text, facts))
    problems.extend(check_windows_limits_section(doc_text, facts))
    problems.extend(check_environment_variables_section(doc_text, facts))
    return problems


def run(root: pathlib.Path, write: bool) -> tuple[list[str], bool]:
    """Validate bound facts and check or write the generated usage block.

    Returns (problems, changed). Raises CliReferenceError on fatal errors (exit 2).
    """
    facts = load_source_facts(root)
    doc_path = root / CLI_DOC_REL
    existing = doc_path.read_text(encoding="utf-8")
    rendered_block = render_usage_block(facts.usage_text)
    updated = replace_marked_block(existing, USAGE_BEGIN_MARKER, USAGE_END_MARKER, rendered_block, CLI_DOC_REL)

    problems = validate_cli_doc(updated, facts)
    changed = existing != updated

    if not write:
        if changed:
            begin_line = existing[: existing.index(USAGE_BEGIN_MARKER)].count("\n") + 1
            problems.insert(
                0,
                f"{CLI_DOC_REL}:{begin_line}: generated cli usage block is out of date "
                "(run tools/docs/generate_cli_reference.py --write)",
            )
        return problems, False

    if problems:
        return problems, False

    if changed:
        doc_path.write_text(updated, encoding="utf-8", newline="\n")
    return [], changed


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="verify generated usage block and bound facts")
    mode.add_argument("--write", action="store_true", help="update generated usage block and verify bound facts")
    args = parser.parse_args(argv)

    try:
        problems, changed = run(args.root.resolve(), write=args.write)
    except CliReferenceError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if problems:
        for problem in problems:
            print(problem)
        print(f"{len(problems)} problem(s) in Caliper CLI reference")
        return 1

    if args.write:
        if changed:
            print(f"Updated {CLI_DOC_REL}")
        else:
            print(f"{CLI_DOC_REL} is already up to date")
    else:
        print("Caliper CLI reference complete and up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
