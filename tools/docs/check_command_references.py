#!/usr/bin/env python3
"""Verify instrument-commands.md and shot-and-serve-commands.md against source code.

Reads C++, CMake, and TOML declarations for Caliper CLI subcommands and verifies
bound facts in docs/reference/instrument-commands.md and
docs/reference/shot-and-serve-commands.md:

  1. Instrument subcommand sections, status words, instrument kinds, pass
     statuses, template project limits, reserved CMake targets, generated file
     table, template manifest defaults, build paths and variables, and info
     block versions and sorted service identifiers.
  2. Shot options, default size and bounds, default frames and bounds, and
     blueprint settle frames.
  3. Serve options, default port and bounds, access token length bounds, random
     token size, bind address, stream path, hub file name and variable, POSIX
     file mode, shutdown close code and reason, read-only interpret exemptions,
     and hub.json keys.

Usage:
  check_command_references.py [--root <repo_root>] [--check]

Exit status:
  0 when every bound check passes;
  1 when documentation drifts from source;
  2 when the root path, required files, or CLI flags are invalid.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys
import tomllib

INSTRUMENT_DOC_REL = "docs/reference/instrument-commands.md"
SHOT_SERVE_DOC_REL = "docs/reference/shot-and-serve-commands.md"
CLI_H_REL = "src/cli/cli.h"
CLI_CPP_REL = "src/cli/cli.cpp"
CLI_BUILD_H_REL = "src/cli/cli_build.h"
CLI_BUILD_CPP_REL = "src/cli/cli_build.cpp"
SHOT_CPP_REL = "src/app/shot.cpp"
MAIN_CPP_REL = "src/app/main.cpp"
HUB_H_REL = "src/protocol/net/hub.h"
HUB_CPP_REL = "src/protocol/net/hub.cpp"
HUB_VIEWER_CPP_REL = "src/protocol/net/hub_viewer.cpp"
DISCOVERY_POSIX_REL = "src/protocol/net/platform/discovery_posix.cpp"
ENV_GEN_H_REL = "src/protocol/env_gen.h"
HOST_VERSION_H_REL = "src/runtime/instrument_host/host_version.h"
NEGOTIATION_CPP_REL = "src/runtime/instrument_host/negotiation.cpp"
LOADER_CPP_REL = "src/runtime/instrument_host/instrument_loader.cpp"
MANIFEST_CPP_REL = "src/runtime/instrument_host/instrument_manifest.cpp"
ABI_H_REL = "sdk/instrument/include/caliper/abi.h"
SERVICES_DIR_REL = "sdk/instrument/include/caliper/services"
LIVE_NET_H_REL = "sdk/c/include/caliper/live_net.h"
VERSIONS_TOML_REL = "registry/versions.toml"
EMBED_TEMPLATE_CMAKE_REL = "cmake/embed_new_template.cmake"
HELLO_MANIFEST_REL = "examples/hello_world/hello_world.caliper.toml"
HELLO_CMAKE_REL = "examples/hello_world/CMakeLists.txt"

REQUIRED_FILES = (
    INSTRUMENT_DOC_REL,
    SHOT_SERVE_DOC_REL,
    CLI_H_REL,
    CLI_CPP_REL,
    CLI_BUILD_H_REL,
    CLI_BUILD_CPP_REL,
    SHOT_CPP_REL,
    MAIN_CPP_REL,
    HUB_H_REL,
    HUB_CPP_REL,
    HUB_VIEWER_CPP_REL,
    DISCOVERY_POSIX_REL,
    ENV_GEN_H_REL,
    HOST_VERSION_H_REL,
    NEGOTIATION_CPP_REL,
    LOADER_CPP_REL,
    MANIFEST_CPP_REL,
    ABI_H_REL,
    LIVE_NET_H_REL,
    VERSIONS_TOML_REL,
    EMBED_TEMPLATE_CMAKE_REL,
    HELLO_MANIFEST_REL,
    HELLO_CMAKE_REL,
)

INSTRUMENT_SUBCOMMANDS = ("list", "check", "install", "new", "build", "info")
SHOT_SERVE_SUBCOMMANDS = ("shot", "serve")

FENCE_RE = re.compile(r"^ {0,3}(`{3,}|~{3,})(.*)$")
H2_RE = re.compile(r"^##[ \t]+(.+?)[ \t]*$")
MD_LINK_RE = re.compile(r"\[[^\]]*\]\([^)]*\)")
TABLE_SEP_RE = re.compile(r"^\|?\s*:?-{3,}:?\s*(?:\|\s*:?-{3,}:?\s*)+\|?$")


class SourceError(Exception):
    """Raised when the repository root or a required source file cannot be read or parsed."""


def read_required(root: pathlib.Path, rel: str) -> str:
    path = root / rel
    if not path.is_file():
        raise SourceError(f"missing required file: {rel}")
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        raise SourceError(f"cannot read {rel}: {exc}") from exc


def require_match(pattern: str, text: str, rel: str, label: str, flags: int = 0) -> re.Match[str]:
    match = re.search(pattern, text, flags)
    if match is None:
        raise SourceError(f"{rel}: could not parse {label}")
    return match


# --- Markdown helpers -----------------------------------------------------------------------------------------------


def strip_backticks(text: str) -> str:
    stripped = text.strip()
    if len(stripped) >= 2 and stripped.startswith("`") and stripped.endswith("`"):
        return stripped[1:-1].strip()
    return stripped


def parse_h2_sections(text: str) -> list[tuple[str, int, list[tuple[int, str]]]]:
    lines = text.splitlines()
    start = 0
    if lines and lines[0].strip() == "---":
        for idx in range(1, len(lines)):
            if lines[idx].strip() in ("---", "..."):
                start = idx + 1
                break

    sections: list[tuple[str, int, list[tuple[int, str]]]] = []
    fence_char: str | None = None
    fence_len = 0
    for idx in range(start, len(lines)):
        line_no = idx + 1
        line = lines[idx]
        m_fence = FENCE_RE.match(line)
        if m_fence:
            marker = m_fence.group(1)
            if fence_char is None:
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len and not m_fence.group(2).strip():
                fence_char = None
                fence_len = 0
            if sections:
                sections[-1][2].append((line_no, line))
            continue

        if fence_char is None:
            m_h2 = H2_RE.match(line)
            if m_h2:
                heading = strip_backticks(m_h2.group(1))
                sections.append((heading, line_no, []))
                continue
        if sections:
            sections[-1][2].append((line_no, line))
    return sections


def split_section_lines(
    lines: list[tuple[int, str]],
) -> tuple[list[tuple[int, str]], list[tuple[int, str, list[tuple[int, str]]]]]:
    prose: list[tuple[int, str]] = []
    blocks: list[tuple[int, str, list[tuple[int, str]]]] = []
    fence_char: str | None = None
    fence_len = 0
    cur_start = 0
    cur_lang = ""
    cur_lines: list[tuple[int, str]] = []

    for line_no, line in lines:
        m_fence = FENCE_RE.match(line)
        if m_fence:
            marker = m_fence.group(1)
            rest = m_fence.group(2).strip()
            if fence_char is None:
                fence_char = marker[0]
                fence_len = len(marker)
                cur_start = line_no
                cur_lang = rest
                cur_lines = []
                continue
            if marker[0] == fence_char and len(marker) >= fence_len and not rest:
                blocks.append((cur_start, cur_lang, cur_lines))
                fence_char = None
                fence_len = 0
                continue
        if fence_char is None:
            prose.append((line_no, line))
        else:
            cur_lines.append((line_no, line))
    return prose, blocks


def split_md_row(line: str) -> list[str]:
    stripped = line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|") and not stripped.endswith("\\|"):
        stripped = stripped[:-1]
    parts = re.split(r"(?<!\\)\|", stripped)
    return [p.replace("\\|", "|").strip() for p in parts]


def extract_tables(
    prose: list[tuple[int, str]],
) -> list[tuple[int, list[str], list[tuple[int, list[str]]]]]:
    tables: list[tuple[int, list[str], list[tuple[int, list[str]]]]] = []
    idx = 0
    count = len(prose)
    while idx + 1 < count:
        line_no, line = prose[idx]
        _, next_line = prose[idx + 1]
        if "|" in line and TABLE_SEP_RE.match(next_line.strip()):
            headers = split_md_row(line)
            rows: list[tuple[int, list[str]]] = []
            idx += 2
            while idx < count and prose[idx][1].strip().startswith("|"):
                r_line_no, r_line = prose[idx]
                rows.append((r_line_no, split_md_row(r_line)))
                idx += 1
            tables.append((line_no, headers, rows))
            continue
        idx += 1
    return tables


def find_table(
    tables: list[tuple[int, list[str], list[tuple[int, list[str]]]]],
    expected_headers: list[str],
) -> tuple[int, list[tuple[int, list[str]]]] | None:
    for header_line, headers, rows in tables:
        if headers == expected_headers:
            return header_line, rows
    return None


def find_in_lines(
    lines: list[tuple[int, str]],
    pattern: str,
    default_line: int,
    flags: int = 0,
) -> tuple[int, re.Match[str] | None]:
    for line_no, line in lines:
        match = re.search(pattern, line, flags)
        if match is not None:
            return line_no, match
    return default_line, None


def strip_md_links(line: str) -> str:
    return MD_LINK_RE.sub("", line)


# --- Source parsers -------------------------------------------------------------------------------------------------


def parse_env_gen_h(text: str) -> dict[str, str]:
    pairs = re.findall(r'inline\s+constexpr\s+char\s+(k[A-Za-z0-9_]+)\[\]\s*=\s*"([^"]+)"', text)
    if not pairs:
        raise SourceError(f"{ENV_GEN_H_REL}: no environment variable constants parsed")
    return dict(pairs)


def resolve_env_const(env_map: dict[str, str], const_name: str, rel: str) -> str:
    if const_name not in env_map:
        raise SourceError(f"{rel}: unknown caliper_env::{const_name} not found in {ENV_GEN_H_REL}")
    return env_map[const_name]


def parse_versions_toml(text: str) -> dict[str, str]:
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"{VERSIONS_TOML_REL}: invalid TOML: {exc}") from exc
    entries = data.get("entries")
    if not isinstance(entries, dict):
        raise SourceError(f"{VERSIONS_TOML_REL}: missing [entries] table")
    out: dict[str, str] = {}
    for key in ("product", "abi_epoch", "sdk_version", "libtorch"):
        entry = entries.get(key)
        if not isinstance(entry, dict) or "value" not in entry:
            raise SourceError(f"{VERSIONS_TOML_REL}: missing entries.{key}.value")
        out[key] = str(entry["value"])
    return out


def extract_usage_entries(cli_h: str) -> dict[str, str]:
    m_usage = require_match(r"usage_text\(\)\s*\{(.*?)\n\}", cli_h, CLI_H_REL, "usage_text()", re.S)
    chunks: list[str] = []
    for raw_line in m_usage.group(1).splitlines():
        if raw_line.lstrip().startswith("#"):
            continue
        for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', raw_line):
            unescaped = lit.replace("\\n", "\n").replace('\\"', '"').replace("\\\\", "\\")
            chunks.append(unescaped)
    full_usage = "".join(chunks)
    if not full_usage.strip():
        raise SourceError(f"{CLI_H_REL}: empty usage_text()")

    entries: dict[str, list[str]] = {}
    current_cmd: str | None = None
    for line in full_usage.splitlines():
        m_named = re.match(r"^(?:usage:\s+|\s+)caliper\s+([a-z][a-z0-9_-]*)\b", line)
        if m_named:
            current_cmd = m_named.group(1)
            entries.setdefault(current_cmd, []).append(line)
            continue
        if re.match(r"^(?:usage:\s+|\s+)caliper\s+(?:--|\[|<)", line):
            current_cmd = None
            continue
        if re.match(r"^\s+--url\s+-\s+", line):
            current_cmd = None
            continue
        if current_cmd is not None and line.startswith(" "):
            entries[current_cmd].append(line)
    return {cmd: "\n".join(lines) for cmd, lines in entries.items()}


def parse_cli_h(text: str) -> dict[str, object]:
    m_enum = require_match(r"enum\s+class\s+Command\s*\{([^}]+)\}", text, CLI_H_REL, "Command enum")
    enum_commands = {part.strip() for part in m_enum.group(1).split(",") if part.strip()}
    subcommands = set(re.findall(r'\barg\s*==\s*"([a-z][a-z0-9_-]*)"', text))
    if not subcommands:
        raise SourceError(f"{CLI_H_REL}: no CLI subcommands parsed")

    usage_entries = extract_usage_entries(text)
    if "shot" not in usage_entries or "serve" not in usage_entries:
        raise SourceError(f"{CLI_H_REL}: usage_text() missing shot or serve entry")
    shot_usage_opts = set(re.findall(r"(--[a-z][a-z0-9-]*)", usage_entries["shot"]))
    serve_usage_opts = set(re.findall(r"(--[a-z][a-z0-9-]*)", usage_entries["serve"]))

    m_shot_opts = require_match(
        r"bool\s+shot_option\s*=\s*false;\s*for\s*\([^{]*\{([^}]+)\}",
        text,
        CLI_H_REL,
        "shot options loop",
        re.S,
    )
    shot_parser_opts = set(re.findall(r'"(--[a-z][a-z0-9-]*)"', m_shot_opts.group(1)))

    m_serve_opts = require_match(
        r"bool\s+serve_option\s*=\s*false;\s*for\s*\([^{]*\{([^}]+)\}",
        text,
        CLI_H_REL,
        "serve options loop",
        re.S,
    )
    serve_parser_opts = set(re.findall(r'"(--[a-z][a-z0-9-]*)"', m_serve_opts.group(1)))

    m_instr = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*!cl\.instrument_dirs\.empty\(\)\s*&&\s*\(([^)]+)\)\)",
        text,
        CLI_H_REL,
        "--instruments eligibility check",
        re.S,
    )
    instr_refused = set(re.findall(r"C::(\w+)", m_instr.group(1)))
    if "Shot" not in instr_refused:
        shot_parser_opts.add("--instruments")
    if "Serve" not in instr_refused:
        serve_parser_opts.add("--instruments")

    m_api = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*\(cl\.api\s*\|\|\s*api_port_given\s*\|\|\s*api_token_file_given\)(.*?)\n\s*cl\.error\s*=",
        text,
        CLI_H_REL,
        "--api eligibility check",
        re.S,
    )
    api_allowed = set(re.findall(r"cl\.command\s*!=\s*C::(\w+)", m_api.group(1)))
    if "Shot" in api_allowed:
        shot_parser_opts.update({"--api", "--api-port", "--api-token-file"})
    if "Serve" in api_allowed:
        serve_parser_opts.update({"--api", "--api-port", "--api-token-file"})

    m_hidden = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*cl\.hidden\b(.*?)\n\s*cl\.error\s*=",
        text,
        CLI_H_REL,
        "--hidden eligibility check",
        re.S,
    )
    hidden_allowed = set(re.findall(r"cl\.command\s*!=\s*C::(\w+)", m_hidden.group(1)))
    if "Shot" in hidden_allowed:
        shot_parser_opts.add("--hidden")
    if "Serve" in hidden_allowed:
        serve_parser_opts.add("--hidden")

    m_url = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*!cl\.url\.empty\(\)(.*?)\n\s*cl\.error\s*=",
        text,
        CLI_H_REL,
        "--url eligibility check",
        re.S,
    )
    url_allowed = set(re.findall(r"cl\.command\s*!=\s*C::(\w+)", m_url.group(1)))
    if "Shot" in url_allowed:
        shot_parser_opts.add("--url")
    if "Serve" in url_allowed:
        serve_parser_opts.add("--url")

    m_ws = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*!cl\.workspace\.empty\(\)(.*?)\n\s*cl\.error\s*=",
        text,
        CLI_H_REL,
        "--workspace eligibility check",
        re.S,
    )
    ws_allowed = set(re.findall(r"cl\.command\s*!=\s*C::(\w+)", m_ws.group(1)))
    if "Shot" in ws_allowed:
        shot_parser_opts.add("--workspace")
    if "Serve" in ws_allowed:
        serve_parser_opts.add("--workspace")

    m_ctl = require_match(
        r"if\s*\(cl\.error\.empty\(\)\s*&&\s*cl\.allow_control\b([^{]+)\{([^}]+)\}",
        text,
        CLI_H_REL,
        "--allow-control eligibility check",
        re.S,
    )
    ctl_allowed = set(re.findall(r"cl\.command\s*!=\s*C::(\w+)", m_ctl.group(1) + "\n" + m_ctl.group(2)))
    if "Shot" in ctl_allowed:
        shot_parser_opts.add("--allow-control")
    if "Serve" in ctl_allowed:
        serve_parser_opts.add("--allow-control")

    shot_width = int(require_match(r"\bint\s+width\s*=\s*(\d+);", text, CLI_H_REL, "shot width").group(1))
    shot_height = int(require_match(r"\bint\s+height\s*=\s*(\d+);", text, CLI_H_REL, "shot height").group(1))
    shot_frames = int(require_match(r"\bint\s+frames\s*=\s*(\d+);", text, CLI_H_REL, "shot frames").group(1))
    shot_max_side = int(
        require_match(r"\bconstexpr\s+int\s+kShotMaxSide\s*=\s*(\d+);", text, CLI_H_REL, "kShotMaxSide").group(1)
    )
    shot_min_side = int(
        require_match(
            r"parse_count\(value\.substr\(0,\s*x\),\s*(\d+),\s*kShotMaxSide\)",
            text,
            CLI_H_REL,
            "shot min side",
        ).group(1)
    )
    m_frames_bounds = require_match(
        r"cl\.frames\s*=\s*cli_detail::parse_count\(value,\s*(\d+),\s*(\d+)\);",
        text,
        CLI_H_REL,
        "shot frames bounds",
    )
    hub_default_port = int(
        require_match(r"\bconstexpr\s+int\s+kDefaultHubPort\s*=\s*(\d+);", text, CLI_H_REL, "kDefaultHubPort").group(1)
    )
    m_port_bounds = require_match(
        r'"--port needs a number from (\d+) to (\d+)',
        text,
        CLI_H_REL,
        "serve port bounds",
    )
    m_port_check = require_match(r"port\s*>\s*(\d+)", text, CLI_H_REL, "serve max port check")
    port_max = int(m_port_bounds.group(2))
    if int(m_port_check.group(1)) != port_max:
        raise SourceError(
            f"{CLI_H_REL}: --port max check ({m_port_check.group(1)}) disagrees with message ({port_max})"
        )

    return {
        "enum_commands": enum_commands,
        "subcommands": subcommands,
        "shot_usage_opts": shot_usage_opts,
        "serve_usage_opts": serve_usage_opts,
        "shot_parser_opts": shot_parser_opts,
        "serve_parser_opts": serve_parser_opts,
        "shot_width": shot_width,
        "shot_height": shot_height,
        "shot_frames": shot_frames,
        "shot_min_side": shot_min_side,
        "shot_max_side": shot_max_side,
        "shot_frames_min": int(m_frames_bounds.group(1)),
        "shot_frames_max": int(m_frames_bounds.group(2)),
        "hub_default_port": hub_default_port,
        "hub_port_min": int(m_port_bounds.group(1)),
        "hub_port_max": port_max,
    }


def eval_new_file_expr(expr: str) -> str:
    parts: list[str] = []
    for raw in expr.split("+"):
        token = raw.strip()
        if token == "n.stem":
            parts.append("<stem>")
        elif len(token) >= 2 and token.startswith('"') and token.endswith('"'):
            parts.append(token[1:-1])
        else:
            raise SourceError(f"{CLI_CPP_REL}: unsupported filename expression in run_new(): {expr}")
    return "".join(parts)


def parse_cli_cpp(text: str) -> dict[str, object]:
    m_passes = require_match(r"bool\s+passes\([^{]+\{([^}]+)\}", text, CLI_CPP_REL, "passes()", re.S)
    passes_statuses = set(re.findall(r"InstrumentStatus::(\w+)", m_passes.group(1)))
    if not passes_statuses:
        raise SourceError(f"{CLI_CPP_REL}: no InstrumentStatus checks parsed in passes()")

    if "instrument_status_word" not in text or "instrument_kind_word" not in text:
        raise SourceError(f"{CLI_CPP_REL}: missing instrument_status_word or instrument_kind_word reference")

    new_default_prefix = require_match(
        r'n\.id\s*=\s*[^?]+\?\s*"([^"]+)"\s*\+\s*arg',
        text,
        CLI_CPP_REL,
        "new default id prefix",
    ).group(1)
    new_short_name_max = int(
        require_match(r"n\.short_name\.size\(\)\s*<=\s*(\d+)", text, CLI_CPP_REL, "new short_name max").group(1)
    )
    m_reserved = require_match(r"kReserved\[\]\s*=\s*\{([^}]+)\};", text, CLI_CPP_REL, "kReserved", re.S)
    new_reserved_targets = re.findall(r'"([^"]+)"', m_reserved.group(1))
    if not new_reserved_targets:
        raise SourceError(f"{CLI_CPP_REL}: empty kReserved array")
    new_reserved_prefix = require_match(
        r'target\.rfind\("([^"]+)",\s*0\)\s*==\s*0',
        text,
        CLI_CPP_REL,
        "reserved prefix",
    ).group(1)

    m_files = require_match(r"files\[\]\s*=\s*\{(.*?)\n\s*\};", text, CLI_CPP_REL, "run_new() files[]", re.S)
    raw_entries = re.findall(r"\{\s*([^,{}]+?)\s*,\s*new_template_\w+\(\)\s*\}", m_files.group(1))
    if not raw_entries:
        raise SourceError(f"{CLI_CPP_REL}: no entries parsed in run_new() files[]")
    new_files = [eval_new_file_expr(expr) for expr in raw_entries]

    m_info = require_match(r"int\s+run_info\([^{]+\{([^}]+)\}", text, CLI_CPP_REL, "run_info()", re.S)
    info_body = m_info.group(1)
    info_keys = re.findall(r'out\s*<<\s*"([a-z_]+)\s+"', info_body)
    if not info_keys:
        raise SourceError(f"{CLI_CPP_REL}: no output keys parsed in run_info()")
    info_sdk_fallback = require_match(
        r'ctx\.sdk_version\.empty\(\)\s*\?\s*"([^"]+)"',
        info_body,
        CLI_CPP_REL,
        "run_info() sdk fallback",
    ).group(1)
    info_other_fallback = require_match(
        r'torch_version\.empty\(\)\s*\?\s*"([^"]+)"',
        info_body,
        CLI_CPP_REL,
        "run_info() libtorch fallback",
    ).group(1)

    return {
        "passes_statuses": passes_statuses,
        "new_default_prefix": new_default_prefix,
        "new_short_name_max": new_short_name_max,
        "new_reserved_targets": new_reserved_targets,
        "new_reserved_prefix": new_reserved_prefix,
        "new_files": new_files,
        "info_keys": info_keys,
        "info_sdk_fallback": info_sdk_fallback,
        "info_other_fallback": info_other_fallback,
    }


def parse_loader_and_manifest(loader_text: str, manifest_text: str) -> tuple[dict[str, str], set[str]]:
    m_status = require_match(
        r"instrument_status_word\([^{]+\{(.*?)\n\}",
        loader_text,
        LOADER_CPP_REL,
        "instrument_status_word()",
        re.S,
    )
    status_pairs = re.findall(r'case\s+InstrumentStatus::(\w+):\s*return\s+"([A-Z]+)";', m_status.group(1))
    status_map = dict(status_pairs)
    for required in ("Ready", "Refused", "Failed", "Shadowed"):
        if required not in status_map:
            raise SourceError(f"{LOADER_CPP_REL}: missing InstrumentStatus::{required} in instrument_status_word()")

    m_kind = require_match(
        r"instrument_kind_word\([^{]+\{([^}]+)\}",
        manifest_text,
        MANIFEST_CPP_REL,
        "instrument_kind_word()",
        re.S,
    )
    kinds = set(re.findall(r'"([a-z]+)"', m_kind.group(1)))
    if not kinds:
        raise SourceError(f"{MANIFEST_CPP_REL}: no kinds parsed in instrument_kind_word()")
    return status_map, kinds


def parse_embed_template_cmake(text: str) -> list[str]:
    entries = re.findall(r'_embed_template_array\(\s*\w+\s+\w+\s+"([^"]+)"', text)
    if not entries:
        raise SourceError(f"{EMBED_TEMPLATE_CMAKE_REL}: no _embed_template_array() calls parsed")
    return [entry.replace("hello_world", "<stem>") for entry in entries]


def parse_hello_manifest(text: str) -> dict[str, object]:
    try:
        data = tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"{HELLO_MANIFEST_REL}: invalid TOML: {exc}") from exc
    inst = data.get("instrument")
    svcs = data.get("services")
    if not isinstance(inst, dict) or not isinstance(svcs, dict):
        raise SourceError(f"{HELLO_MANIFEST_REL}: missing [instrument] or [services] table")
    version = inst.get("version")
    tag = inst.get("tag")
    required = svcs.get("required")
    if not isinstance(version, str) or not isinstance(tag, str) or not isinstance(required, list):
        raise SourceError(f"{HELLO_MANIFEST_REL}: missing version, tag, or services.required")
    return {"version": version, "tag": tag, "required_services": [str(s) for s in required]}


def parse_cli_build(
    build_h: str,
    build_cpp: str,
    env_map: dict[str, str],
    hello_cmake: str,
) -> dict[str, object]:
    sdk_config_path = require_match(
        r'sdk_config_file\(\)\s*\{\s*return\s*"([^"]+)"',
        build_h,
        CLI_BUILD_H_REL,
        "sdk_config_file()",
    ).group(1)
    if "sdk_config_file()" not in build_cpp:
        raise SourceError(f"{CLI_BUILD_CPP_REL}: missing sdk_config_file() call")

    sdk_const = require_match(
        r"find_sdk_prefix\(\s*std::getenv\(caliper_env::(k[A-Za-z0-9_]+)\)",
        build_cpp,
        CLI_BUILD_CPP_REL,
        "CALIPER_SDK_DIR lookup",
    ).group(1)
    cmake_const = require_match(
        r"find_cmake\(\s*std::getenv\(caliper_env::(k[A-Za-z0-9_]+)\)",
        build_cpp,
        CLI_BUILD_CPP_REL,
        "CALIPER_CMAKE lookup",
    ).group(1)
    cmake_min = require_match(
        r"install CMake ([0-9]+\.[0-9]+) or later",
        build_cpp,
        CLI_BUILD_CPP_REL,
        "CMake minimum version",
    ).group(1)
    hello_cmake_min = require_match(
        r"cmake_minimum_required\(VERSION ([0-9]+\.[0-9]+)\)",
        hello_cmake,
        HELLO_CMAKE_REL,
        "cmake_minimum_required version",
    ).group(1)
    return {
        "sdk_config_path": sdk_config_path,
        "sdk_dir_env": resolve_env_const(env_map, sdk_const, CLI_BUILD_CPP_REL),
        "cmake_env": resolve_env_const(env_map, cmake_const, CLI_BUILD_CPP_REL),
        "cmake_min_version": cmake_min,
        "hello_cmake_min_version": hello_cmake_min,
    }


def parse_host_info(
    host_ver_h: str,
    abi_h: str,
    negotiation_cpp: str,
    services_dir: pathlib.Path,
) -> dict[str, object]:
    host_version = require_match(
        r'kHostVersionStr\s*=\s*"([^"]+)"',
        host_ver_h,
        HOST_VERSION_H_REL,
        "kHostVersionStr",
    ).group(1)
    abi_epoch = require_match(
        r"^\s*#define\s+CALIPER_ABI_EPOCH\s+(\d+)\b",
        abi_h,
        ABI_H_REL,
        "CALIPER_ABI_EPOCH",
        re.M,
    ).group(1)
    m_ids = require_match(
        r"host_service_ids\(\)\s*\{[^}]*ids\s*=\s*\{([^}]+)\};",
        negotiation_cpp,
        NEGOTIATION_CPP_REL,
        "host_service_ids()",
        re.S,
    )
    macros = re.findall(r"\b(CALIPER_[A-Z0-9_]+)\b", m_ids.group(1))
    if not macros:
        raise SourceError(f"{NEGOTIATION_CPP_REL}: no service macros parsed in host_service_ids()")

    if not services_dir.is_dir():
        raise SourceError(f"missing required directory: {SERVICES_DIR_REL}")
    header_files = sorted(services_dir.glob("*.h"))
    if not header_files:
        raise SourceError(f"{SERVICES_DIR_REL}: no service headers found")

    macro_map: dict[str, str] = {}
    for header in header_files:
        content = header.read_text(encoding="utf-8")
        for macro_name, svc_id in re.findall(
            r'^\s*#define\s+(CALIPER_[A-Z0-9_]+)\s+"(caliper\.[a-z0-9_.]+)"',
            content,
            re.M,
        ):
            macro_map[macro_name] = svc_id

    resolved: list[str] = []
    for macro in macros:
        if macro not in macro_map:
            raise SourceError(f"{NEGOTIATION_CPP_REL}: unresolved service macro {macro} in {SERVICES_DIR_REL}")
        resolved.append(macro_map[macro])

    return {
        "host_version": host_version,
        "abi_epoch": abi_epoch,
        "services": sorted(set(resolved)),
    }


def parse_shot_cpp(text: str) -> dict[str, object]:
    settle = int(
        require_match(
            r"\bconstexpr\s+int\s+kBlueprintSettle\s*=\s*(\d+);",
            text,
            SHOT_CPP_REL,
            "kBlueprintSettle",
        ).group(1)
    )
    return {"blueprint_settle_frames": settle}


def parse_serve_sources(
    hub_h: str,
    hub_cpp: str,
    hub_viewer_cpp: str,
    discovery_posix: str,
    live_net_h: str,
    main_cpp: str,
    env_map: dict[str, str],
) -> dict[str, object]:
    bind_host = require_match(r'std::string\s+host\s*=\s*"([^"]+)";', hub_h, HUB_H_REL, "HubOptions::host").group(1)
    if "CALIPER_NET_PATH" not in hub_h or "CALIPER_NET_PATH" not in hub_cpp:
        raise SourceError(f"{HUB_H_REL}: missing CALIPER_NET_PATH reference")
    stream_path = require_match(
        r'^\s*#define\s+CALIPER_NET_PATH\s+"([^"]+)"',
        live_net_h,
        LIVE_NET_H_REL,
        "CALIPER_NET_PATH",
        re.M,
    ).group(1)
    token_min = int(
        require_match(
            r"^\s*#define\s+CALIPER_NET_TOKEN_MIN\s+(\d+)u?\b",
            live_net_h,
            LIVE_NET_H_REL,
            "CALIPER_NET_TOKEN_MIN",
            re.M,
        ).group(1)
    )
    token_max = int(
        require_match(
            r"^\s*#define\s+CALIPER_NET_TOKEN_MAX\s+(\d+)u?\b",
            live_net_h,
            LIVE_NET_H_REL,
            "CALIPER_NET_TOKEN_MAX",
            re.M,
        ).group(1)
    )
    close_going_away = int(
        require_match(
            r"^\s*#define\s+CALIPER_NET_CLOSE_GOING_AWAY\s+(\d+)\b",
            live_net_h,
            LIVE_NET_H_REL,
            "CALIPER_NET_CLOSE_GOING_AWAY",
            re.M,
        ).group(1)
    )
    bye_shutdown = require_match(
        r'^\s*#define\s+CALIPER_NET_BYE_SHUTDOWN\s+"([^"]+)"',
        live_net_h,
        LIVE_NET_H_REL,
        "CALIPER_NET_BYE_SHUTDOWN",
        re.M,
    ).group(1)
    err_forbidden = require_match(
        r'^\s*#define\s+CALIPER_NET_ERR_FORBIDDEN\s+"([^"]+)"',
        live_net_h,
        LIVE_NET_H_REL,
        "CALIPER_NET_ERR_FORBIDDEN",
        re.M,
    ).group(1)

    if "CALIPER_NET_CLOSE_GOING_AWAY" not in hub_cpp or "CALIPER_NET_BYE_SHUTDOWN" not in hub_cpp:
        raise SourceError(f"{HUB_CPP_REL}: missing shutdown close code or BYE reason reference")

    m_rand = require_match(r"random_token\(\)\s*\{([^}]+)\}", hub_cpp, HUB_CPP_REL, "random_token()", re.S)
    random_bytes = int(require_match(r"uint8_t\s+\w+\[(\d+)\];", m_rand.group(1), HUB_CPP_REL, "random_token bytes").group(1))
    random_chars = (random_bytes * 8 + 5) // 6

    m_hub_json = require_match(r"hub_file_text\([^{]+\{([^}]+)\}", hub_cpp, HUB_CPP_REL, "hub_file_text()", re.S)
    hub_sets = re.findall(r'j\.set\("([^"]+)",\s*(.+?)\);', m_hub_json.group(1))
    if not hub_sets:
        raise SourceError(f"{HUB_CPP_REL}: no keys parsed in hub_file_text()")
    hub_json_keys = [k for k, _ in hub_sets]
    hub_json_values = dict(hub_sets)
    if "version" not in hub_json_values:
        raise SourceError(f"{HUB_CPP_REL}: hub_file_text() missing version key")
    m_ver = require_match(r"^(\d+)$", hub_json_values["version"].strip(), HUB_CPP_REL, "hub.json version")
    hub_json_version = m_ver.group(1)

    m_read = require_match(
        r"const\s+bool\s+read\s*=\s*ctl\.op\s*==\s*CALIPER_NET_OP_INTERPRET([^;]+);",
        hub_viewer_cpp,
        HUB_VIEWER_CPP_REL,
        "read-only interpret exemptions",
        re.S,
    )
    read_expr = m_read.group(1)
    prefixes = [p + "*" for p in re.findall(r'\.rfind\("([^"]+)",\s*0\)\s*==\s*0', read_expr)]
    exacts = re.findall(r'==\s*"([^"]+)"', read_expr)
    interpret_exemptions = set(prefixes) | set(exacts)
    if not interpret_exemptions:
        raise SourceError(f"{HUB_VIEWER_CPP_REL}: no read-only interpret exemptions parsed")

    hub_file_mode = require_match(
        r"::open\([^,]+,\s*[^,]+,\s*(0[0-7]{3})\)",
        discovery_posix,
        DISCOVERY_POSIX_REL,
        "hub file POSIX permissions",
    ).group(1)

    m_serve_block = require_match(
        r"if\s*\(cl\.command\s*==\s*Command::Serve\)\s*\{([^}]+)\}",
        main_cpp,
        MAIN_CPP_REL,
        "Command::Serve hub file block",
        re.S,
    )
    hub_env_const = require_match(
        r"std::getenv\(caliper_env::(k[A-Za-z0-9_]+)\)",
        m_serve_block.group(1),
        MAIN_CPP_REL,
        "CALIPER_HUB_FILE lookup",
    ).group(1)
    hub_file_name = require_match(
        r'app_data_path\("([^"]+)"\)',
        m_serve_block.group(1),
        MAIN_CPP_REL,
        "hub.json default filename",
    ).group(1)

    return {
        "bind_host": bind_host,
        "stream_path": stream_path,
        "token_min": token_min,
        "token_max": token_max,
        "random_token_bytes": random_bytes,
        "random_token_chars": random_chars,
        "close_going_away": close_going_away,
        "bye_shutdown": bye_shutdown,
        "err_forbidden": err_forbidden,
        "interpret_exemptions": interpret_exemptions,
        "hub_file_mode": hub_file_mode,
        "hub_file_env": resolve_env_const(env_map, hub_env_const, MAIN_CPP_REL),
        "hub_file_name": hub_file_name,
        "hub_json_keys": hub_json_keys,
        "hub_json_version": hub_json_version,
    }


# --- Document checkers ----------------------------------------------------------------------------------------------


def format_issue(rel: str, line_no: int, message: str) -> str:
    return f"{rel}:{line_no}: {message}"


def check_options_table(
    rel: str,
    section_line: int,
    prose: list[tuple[int, str]],
    subcommand: str,
    parser_opts: set[str],
    usage_opts: set[str],
    problems: list[str],
) -> dict[str, tuple[int, str, str]]:
    tables = extract_tables(prose)
    found = find_table(tables, ["Option", "Meaning"])
    if found is None:
        problems.append(format_issue(rel, section_line, f"`caliper {subcommand}` missing `Option | Meaning` table"))
        return {}

    header_line, rows = found
    doc_opts: dict[str, tuple[int, str, str]] = {}
    for row_line, cells in rows:
        if len(cells) < 2:
            problems.append(format_issue(rel, row_line, f"malformed option table row in `caliper {subcommand}`"))
            continue
        raw_opt = strip_backticks(cells[0])
        flag = raw_opt.split()[0] if raw_opt.split() else ""
        if not re.fullmatch(r"--[a-z][a-z0-9-]*", flag):
            problems.append(format_issue(rel, row_line, f"unrecognized option flag `{cells[0]}` in `caliper {subcommand}`"))
            continue
        if flag in doc_opts:
            problems.append(format_issue(rel, row_line, f"duplicate option `{flag}` in `caliper {subcommand}` table"))
            continue
        doc_opts[flag] = (row_line, cells[0], cells[1])

    doc_set = set(doc_opts)
    for label, expected in (("parse_command_line()", parser_opts), ("usage_text()", usage_opts)):
        missing = sorted(expected - doc_set)
        extra = sorted(doc_set - expected)
        if missing:
            problems.append(
                format_issue(
                    rel,
                    header_line,
                    f"`caliper {subcommand}` Options table omits option(s) from {CLI_H_REL} {label}: {', '.join(missing)}",
                )
            )
        if extra:
            problems.append(
                format_issue(
                    rel,
                    header_line,
                    f"`caliper {subcommand}` Options table lists option(s) not permitted by {CLI_H_REL} {label}: {', '.join(extra)}",
                )
            )
    return doc_opts


def check_instrument_commands(
    doc_text: str,
    cli_h: dict[str, object],
    cli_cpp: dict[str, object],
    status_map: dict[str, str],
    manifest_kinds: set[str],
    embed_files: list[str],
    hello_manifest: dict[str, object],
    cli_build: dict[str, object],
    versions: dict[str, str],
    host_info: dict[str, object],
) -> list[str]:
    rel = INSTRUMENT_DOC_REL
    problems: list[str] = []

    subcommands = cli_h["subcommands"]
    enum_commands = cli_h["enum_commands"]
    assert isinstance(subcommands, set) and isinstance(enum_commands, set)
    for cmd in INSTRUMENT_SUBCOMMANDS:
        if cmd not in subcommands or cmd.capitalize() not in enum_commands:
            problems.append(format_issue(rel, 1, f"`caliper {cmd}` is not defined in {CLI_H_REL}"))

    sections_list = parse_h2_sections(doc_text)
    expected_headings = [f"caliper {cmd}" for cmd in INSTRUMENT_SUBCOMMANDS]
    actual_headings = [name for name, _, _ in sections_list]
    if actual_headings != expected_headings:
        missing_sec = [h for h in expected_headings if h not in actual_headings]
        extra_sec = [h for h in actual_headings if h not in expected_headings]
        if missing_sec:
            problems.append(format_issue(rel, 1, f"missing subcommand section(s): {', '.join(missing_sec)}"))
        if extra_sec:
            problems.append(format_issue(rel, 1, f"unexpected section(s): {', '.join(extra_sec)}"))
        if not missing_sec and not extra_sec:
            problems.append(format_issue(rel, 1, f"subcommand section order differs from {expected_headings}"))

    sections = {name: (line_no, lines) for name, line_no, lines in sections_list}

    # --- caliper list ---
    if "caliper list" in sections:
        sec_line, sec_lines = sections["caliper list"]
        prose, _ = split_section_lines(sec_lines)
        expected_statuses = {status_map[k] for k in ("Ready", "Refused", "Failed", "Shadowed")}
        st_line, st_match = find_in_lines(
            [(ln, strip_md_links(tx)) for ln, tx in prose],
            r"The status is [^.]+\.",
            sec_line,
        )
        if st_match is None:
            problems.append(format_issue(rel, st_line, "`caliper list` missing status token sentence"))
        else:
            doc_statuses = set(re.findall(r"`([A-Z]+)`", st_match.group(0)))
            if doc_statuses != expected_statuses:
                problems.append(
                    format_issue(
                        rel,
                        st_line,
                        f"`caliper list` statuses {sorted(doc_statuses)} do not match source {sorted(expected_statuses)}",
                    )
                )

        kd_line, kd_match = find_in_lines(
            [(ln, strip_md_links(tx)) for ln, tx in prose],
            r"The kind is [^.]+\.",
            sec_line,
        )
        if kd_match is None:
            problems.append(format_issue(rel, kd_line, "`caliper list` missing instrument kind sentence"))
        else:
            doc_kinds = set(re.findall(r"`([a-z]+)`", kd_match.group(0)))
            if doc_kinds != manifest_kinds:
                problems.append(
                    format_issue(
                        rel,
                        kd_line,
                        f"`caliper list` kinds {sorted(doc_kinds)} do not match source {sorted(manifest_kinds)}",
                    )
                )

    # --- caliper check ---
    if "caliper check" in sections:
        sec_line, sec_lines = sections["caliper check"]
        prose, _ = split_section_lines(sec_lines)
        passes_statuses = cli_cpp["passes_statuses"]
        assert isinstance(passes_statuses, set)
        expected_pass = {status_map[k] for k in passes_statuses}
        p_line, p_match = find_in_lines(prose, r"An instrument passes when [^.]+\.", sec_line)
        if p_match is None:
            problems.append(format_issue(rel, p_line, "`caliper check` missing pass-status rule"))
        else:
            doc_pass = set(re.findall(r"`([A-Z]+)`", p_match.group(0)))
            if doc_pass != expected_pass:
                problems.append(
                    format_issue(
                        rel,
                        p_line,
                        f"`caliper check` pass statuses {sorted(doc_pass)} do not match {CLI_CPP_REL} {sorted(expected_pass)}",
                    )
                )

    # --- caliper new ---
    if "caliper new" in sections:
        sec_line, sec_lines = sections["caliper new"]
        prose, _ = split_section_lines(sec_lines)

        max_len = cli_cpp["new_short_name_max"]
        ln_len, m_len = find_in_lines(prose, r"at most (\d+) characters", sec_line)
        if m_len is None or int(m_len.group(1)) != max_len:
            got = m_len.group(1) if m_len else "missing"
            problems.append(
                format_issue(rel, ln_len, f"`caliper new` short-name max length is {got}, expected {max_len}")
            )

        default_prefix = cli_cpp["new_default_prefix"]
        ln_pfx, m_pfx = find_in_lines(prose, r"id is `([^`]+)<name>`", sec_line)
        if m_pfx is None or m_pfx.group(1) != default_prefix:
            got = m_pfx.group(1) if m_pfx else "missing"
            problems.append(
                format_issue(rel, ln_pfx, f"`caliper new` default id prefix is `{got}`, expected `{default_prefix}`")
            )

        reserved_prefix = cli_cpp["new_reserved_prefix"]
        ln_rpfx, m_rpfx = find_in_lines(prose, r"start with `([a-z0-9_]+)`", sec_line)
        if m_rpfx is None or m_rpfx.group(1) != reserved_prefix:
            got = m_rpfx.group(1) if m_rpfx else "missing"
            problems.append(
                format_issue(rel, ln_rpfx, f"`caliper new` reserved prefix is `{got}`, expected `{reserved_prefix}`")
            )

        reserved_targets = cli_cpp["new_reserved_targets"]
        assert isinstance(reserved_targets, list)
        expected_reserved = set(reserved_targets)
        ln_res, m_res = find_in_lines(prose, r"reserves \(([^)]+)\)", sec_line)
        if m_res is None:
            problems.append(format_issue(rel, ln_res, "`caliper new` missing reserved CMake target list"))
        else:
            doc_res_list = re.findall(r"`([a-z0-9_]+)`", m_res.group(1))
            doc_res = set(doc_res_list)
            if len(doc_res_list) != len(doc_res):
                problems.append(format_issue(rel, ln_res, "`caliper new` reserved CMake target list has duplicates"))
            missing_res = sorted(expected_reserved - doc_res)
            extra_res = sorted(doc_res - expected_reserved)
            if missing_res:
                problems.append(
                    format_issue(
                        rel,
                        ln_res,
                        f"`caliper new` omits reserved CMake target(s) from {CLI_CPP_REL}: {', '.join(missing_res)}",
                    )
                )
            if extra_res:
                problems.append(
                    format_issue(
                        rel,
                        ln_res,
                        f"`caliper new` lists reserved CMake target(s) absent from {CLI_CPP_REL}: {', '.join(extra_res)}",
                    )
                )

        new_files = cli_cpp["new_files"]
        assert isinstance(new_files, list)
        tables = extract_tables(prose)
        found_files = find_table(tables, ["File", "Contents"])
        if found_files is None:
            problems.append(format_issue(rel, sec_line, "`caliper new` missing `File | Contents` table"))
        else:
            tbl_line, tbl_rows = found_files
            doc_files = [strip_backticks(cells[0]) for _, cells in tbl_rows if cells]
            if doc_files != new_files:
                problems.append(
                    format_issue(
                        rel,
                        tbl_line,
                        f"`caliper new` File table {doc_files} does not match {CLI_CPP_REL} {new_files}",
                    )
                )
            if doc_files != embed_files:
                problems.append(
                    format_issue(
                        rel,
                        tbl_line,
                        f"`caliper new` File table {doc_files} does not match {EMBED_TEMPLATE_CMAKE_REL} {embed_files}",
                    )
                )

            manifest_row = next(((ln, c) for ln, c in tbl_rows if c and strip_backticks(c[0]) == "<stem>.caliper.toml"), None)
            if manifest_row is None:
                problems.append(format_issue(rel, tbl_line, "`caliper new` File table missing `<stem>.caliper.toml` row"))
            else:
                mrow_line, mrow_cells = manifest_row
                mrow_text = mrow_cells[1] if len(mrow_cells) > 1 else ""
                m_ver = re.search(r"version `([^`]+)`", mrow_text)
                if m_ver is None or m_ver.group(1) != hello_manifest["version"]:
                    got = m_ver.group(1) if m_ver else "missing"
                    problems.append(
                        format_issue(
                            rel,
                            mrow_line,
                            f"`caliper new` manifest version is `{got}`, expected `{hello_manifest['version']}`",
                        )
                    )
                m_tag = re.search(r'`tag = "([^"]+)"`', mrow_text)
                if m_tag is None or m_tag.group(1) != hello_manifest["tag"]:
                    got = m_tag.group(1) if m_tag else "missing"
                    problems.append(
                        format_issue(
                            rel,
                            mrow_line,
                            f"`caliper new` manifest tag is `{got}`, expected `{hello_manifest['tag']}`",
                        )
                    )
                doc_req_svcs = re.findall(r"`(caliper\.[a-z0-9_]+\.v[0-9_]+)`", mrow_text)
                expected_req_svcs = hello_manifest["required_services"]
                if doc_req_svcs != expected_req_svcs:
                    problems.append(
                        format_issue(
                            rel,
                            mrow_line,
                            f"`caliper new` required services {doc_req_svcs} do not match {HELLO_MANIFEST_REL} {expected_req_svcs}",
                        )
                    )

    # --- caliper build ---
    if "caliper build" in sections:
        sec_line, sec_lines = sections["caliper build"]
        prose, _ = split_section_lines(sec_lines)

        sdk_cfg = str(cli_build["sdk_config_path"])
        _, m_cfg = find_in_lines(prose, re.escape(f"`{sdk_cfg}`"), sec_line)
        if m_cfg is None:
            problems.append(format_issue(rel, sec_line, f"`caliper build` missing SDK config path `{sdk_cfg}`"))

        sdk_env = str(cli_build["sdk_dir_env"])
        _, m_sdk_env = find_in_lines(prose, re.escape(f"`{sdk_env}`"), sec_line)
        if m_sdk_env is None:
            problems.append(format_issue(rel, sec_line, f"`caliper build` missing environment variable `{sdk_env}`"))

        cmake_env = str(cli_build["cmake_env"])
        _, m_cmake_env = find_in_lines(prose, re.escape(f"`{cmake_env}`"), sec_line)
        if m_cmake_env is None:
            problems.append(format_issue(rel, sec_line, f"`caliper build` missing environment variable `{cmake_env}`"))

        cmake_min = str(cli_build["cmake_min_version"])
        hello_cmake_min = str(cli_build["hello_cmake_min_version"])
        ln_cm, m_cm = find_in_lines(prose, r"install CMake ([0-9]+\.[0-9]+) or later", sec_line)
        if m_cm is None or m_cm.group(1) != cmake_min:
            got = m_cm.group(1) if m_cm else "missing"
            problems.append(
                format_issue(rel, ln_cm, f"`caliper build` CMake minimum version is {got}, expected {cmake_min}")
            )
        if cmake_min != hello_cmake_min:
            problems.append(
                format_issue(
                    rel,
                    ln_cm,
                    f"{CLI_BUILD_CPP_REL} CMake minimum ({cmake_min}) disagrees with {HELLO_CMAKE_REL} ({hello_cmake_min})",
                )
            )

    # --- caliper info ---
    if "caliper info" in sections:
        sec_line, sec_lines = sections["caliper info"]
        prose, blocks = split_section_lines(sec_lines)

        sdk_fb = str(cli_cpp["info_sdk_fallback"])
        other_fb = str(cli_cpp["info_other_fallback"])
        if find_in_lines(prose, re.escape(f"`{sdk_fb}`"), sec_line)[1] is None:
            problems.append(format_issue(rel, sec_line, f"`caliper info` missing fallback `{sdk_fb}`"))
        if find_in_lines(prose, re.escape(f"`{other_fb}`"), sec_line)[1] is None:
            problems.append(format_issue(rel, sec_line, f"`caliper info` missing fallback `{other_fb}`"))

        if not blocks:
            problems.append(format_issue(rel, sec_line, "`caliper info` missing example output block"))
        else:
            block_line, _, block_lines = blocks[0]
            scalar_rows: list[tuple[int, str, str]] = []
            before_ellipsis: list[tuple[int, str]] = []
            after_ellipsis: list[tuple[int, str]] = []
            saw_ellipsis = False
            for ln, raw in block_lines:
                stripped = raw.strip()
                if not stripped:
                    continue
                if stripped == "...":
                    saw_ellipsis = True
                    continue
                parts = stripped.split(None, 1)
                if len(parts) != 2:
                    problems.append(format_issue(rel, ln, f"unexpected `caliper info` line `{stripped}`"))
                    continue
                key, val = parts
                if key == "service":
                    if saw_ellipsis:
                        after_ellipsis.append((ln, val))
                    else:
                        before_ellipsis.append((ln, val))
                else:
                    scalar_rows.append((ln, key, val))

            info_keys = cli_cpp["info_keys"]
            assert isinstance(info_keys, list)
            expected_scalar_keys = [k for k in info_keys if k != "service"]
            actual_scalar_keys = [k for _, k, _ in scalar_rows]
            if actual_scalar_keys != expected_scalar_keys:
                problems.append(
                    format_issue(
                        rel,
                        block_line,
                        f"`caliper info` keys {actual_scalar_keys} do not match {CLI_CPP_REL} {expected_scalar_keys}",
                    )
                )

            scalar_map = {k: (ln, v) for ln, k, v in scalar_rows}
            expected_values = (
                ("version", versions["product"], VERSIONS_TOML_REL),
                ("host", str(host_info["host_version"]), HOST_VERSION_H_REL),
                ("abi_epoch", versions["abi_epoch"], VERSIONS_TOML_REL),
                ("abi_epoch", str(host_info["abi_epoch"]), ABI_H_REL),
                ("sdk", versions["sdk_version"], VERSIONS_TOML_REL),
                ("libtorch", versions["libtorch"], VERSIONS_TOML_REL),
            )
            for key, expected_val, src_rel in expected_values:
                if key not in scalar_map:
                    problems.append(format_issue(rel, block_line, f"`caliper info` block missing `{key}` line"))
                    continue
                kv_line, kv_val = scalar_map[key]
                if kv_val != expected_val:
                    problems.append(
                        format_issue(
                            rel,
                            kv_line,
                            f"`caliper info` `{key}` is `{kv_val}`, expected `{expected_val}` from {src_rel}",
                        )
                    )

            if "ui_stack" in scalar_map:
                ui_line, ui_val = scalar_map["ui_stack"]
                if not re.fullmatch(r"[0-9a-f]{16}", ui_val):
                    problems.append(
                        format_issue(rel, ui_line, f"`caliper info` `ui_stack` `{ui_val}` is not a 16-hex-char hash")
                    )

            sorted_services = host_info["services"]
            assert isinstance(sorted_services, list)
            if saw_ellipsis:
                if len(before_ellipsis) < 2 or len(after_ellipsis) < 1:
                    problems.append(
                        format_issue(
                            rel,
                            block_line,
                            "`caliper info` service block with `...` must show at least the first two and last service IDs",
                        )
                    )
                else:
                    got_head = [v for _, v in before_ellipsis]
                    exp_head = sorted_services[: len(got_head)]
                    if got_head != exp_head:
                        problems.append(
                            format_issue(
                                rel,
                                before_ellipsis[0][0],
                                f"`caliper info` leading services {got_head} do not match sorted {NEGOTIATION_CPP_REL} prefix {exp_head}",
                            )
                        )
                    got_tail = [v for _, v in after_ellipsis]
                    exp_tail = sorted_services[-len(got_tail) :]
                    if got_tail != exp_tail:
                        problems.append(
                            format_issue(
                                rel,
                                after_ellipsis[0][0],
                                f"`caliper info` trailing service(s) {got_tail} do not match sorted {NEGOTIATION_CPP_REL} suffix {exp_tail}",
                            )
                        )
            else:
                got_all = [v for _, v in before_ellipsis]
                if got_all != sorted_services:
                    first_ln = before_ellipsis[0][0] if before_ellipsis else block_line
                    problems.append(
                        format_issue(
                            rel,
                            first_ln,
                            f"`caliper info` services {got_all} do not match sorted {NEGOTIATION_CPP_REL} {sorted_services}",
                        )
                    )

    return problems


def check_shot_and_serve_commands(
    doc_text: str,
    cli_h: dict[str, object],
    shot_cpp: dict[str, object],
    serve_src: dict[str, object],
) -> list[str]:
    rel = SHOT_SERVE_DOC_REL
    problems: list[str] = []

    subcommands = cli_h["subcommands"]
    enum_commands = cli_h["enum_commands"]
    assert isinstance(subcommands, set) and isinstance(enum_commands, set)
    for cmd in SHOT_SERVE_SUBCOMMANDS:
        if cmd not in subcommands or cmd.capitalize() not in enum_commands:
            problems.append(format_issue(rel, 1, f"`caliper {cmd}` is not defined in {CLI_H_REL}"))

    sections_list = parse_h2_sections(doc_text)
    expected_headings = [f"caliper {cmd}" for cmd in SHOT_SERVE_SUBCOMMANDS]
    actual_headings = [name for name, _, _ in sections_list]
    if actual_headings != expected_headings:
        problems.append(
            format_issue(rel, 1, f"H2 sections {actual_headings} do not match expected {expected_headings}")
        )

    sections = {name: (line_no, lines) for name, line_no, lines in sections_list}

    # --- caliper shot ---
    if "caliper shot" in sections:
        sec_line, sec_lines = sections["caliper shot"]
        prose, _ = split_section_lines(sec_lines)
        shot_parser_opts = cli_h["shot_parser_opts"]
        shot_usage_opts = cli_h["shot_usage_opts"]
        assert isinstance(shot_parser_opts, set) and isinstance(shot_usage_opts, set)
        shot_opts = check_options_table(
            rel,
            sec_line,
            prose,
            "shot",
            shot_parser_opts,
            shot_usage_opts,
            problems,
        )

        if "--size" in shot_opts:
            sz_line, _, sz_meaning = shot_opts["--size"]
            m_bounds = re.search(r"from (\d+) to (\d+)", sz_meaning)
            exp_bounds = (cli_h["shot_min_side"], cli_h["shot_max_side"])
            if m_bounds is None or (int(m_bounds.group(1)), int(m_bounds.group(2))) != exp_bounds:
                got = f"{m_bounds.group(1)}..{m_bounds.group(2)}" if m_bounds else "missing"
                problems.append(
                    format_issue(
                        rel,
                        sz_line,
                        f"`caliper shot` `--size` bounds are {got}, expected {exp_bounds[0]}..{exp_bounds[1]}",
                    )
                )
            m_def = re.search(r"default is `?(\d+)x(\d+)`?", sz_meaning, re.I)
            exp_def = (cli_h["shot_width"], cli_h["shot_height"])
            if m_def is None or (int(m_def.group(1)), int(m_def.group(2))) != exp_def:
                got = f"{m_def.group(1)}x{m_def.group(2)}" if m_def else "missing"
                problems.append(
                    format_issue(
                        rel,
                        sz_line,
                        f"`caliper shot` `--size` default is {got}, expected {exp_def[0]}x{exp_def[1]}",
                    )
                )

        if "--frames" in shot_opts:
            fr_line, _, fr_meaning = shot_opts["--frames"]
            m_fbounds = re.search(r"from (\d+) to (\d+)", fr_meaning)
            exp_fbounds = (cli_h["shot_frames_min"], cli_h["shot_frames_max"])
            if m_fbounds is None or (int(m_fbounds.group(1)), int(m_fbounds.group(2))) != exp_fbounds:
                got = f"{m_fbounds.group(1)}..{m_fbounds.group(2)}" if m_fbounds else "missing"
                problems.append(
                    format_issue(
                        rel,
                        fr_line,
                        f"`caliper shot` `--frames` bounds are {got}, expected {exp_fbounds[0]}..{exp_fbounds[1]}",
                    )
                )
            m_fdef = re.search(r"default is `?(\d+)`?", fr_meaning, re.I)
            exp_fdef = cli_h["shot_frames"]
            if m_fdef is None or int(m_fdef.group(1)) != exp_fdef:
                got = m_fdef.group(1) if m_fdef else "missing"
                problems.append(
                    format_issue(rel, fr_line, f"`caliper shot` `--frames` default is {got}, expected {exp_fdef}")
                )

        settle_frames = shot_cpp["blueprint_settle_frames"]
        ln_settle, m_settle = find_in_lines(prose, r"at least (\d+) more frames", sec_line)
        if m_settle is None or int(m_settle.group(1)) != settle_frames:
            got = m_settle.group(1) if m_settle else "missing"
            problems.append(
                format_issue(
                    rel,
                    ln_settle,
                    f"`caliper shot` blueprint post-open fit frames is {got}, expected {settle_frames} from {SHOT_CPP_REL}",
                )
            )

    # --- caliper serve ---
    if "caliper serve" in sections:
        sec_line, sec_lines = sections["caliper serve"]
        prose, blocks = split_section_lines(sec_lines)
        serve_parser_opts = cli_h["serve_parser_opts"]
        serve_usage_opts = cli_h["serve_usage_opts"]
        assert isinstance(serve_parser_opts, set) and isinstance(serve_usage_opts, set)
        serve_opts = check_options_table(
            rel,
            sec_line,
            prose,
            "serve",
            serve_parser_opts,
            serve_usage_opts,
            problems,
        )

        bind_host = str(serve_src["bind_host"])
        stream_path = str(serve_src["stream_path"])
        default_port = cli_h["hub_default_port"]

        ln_host, m_host = find_in_lines(prose, r"listens on ([0-9.]+) only", sec_line)
        if m_host is None or m_host.group(1) != bind_host:
            got = m_host.group(1) if m_host else "missing"
            problems.append(
                format_issue(rel, ln_host, f"`caliper serve` bind address is `{got}`, expected `{bind_host}`")
            )

        if "--port" in serve_opts:
            pt_line, _, pt_meaning = serve_opts["--port"]
            m_pbounds = re.search(r"(\d+) to (\d+)", pt_meaning)
            exp_pbounds = (cli_h["hub_port_min"], cli_h["hub_port_max"])
            if m_pbounds is None or (int(m_pbounds.group(1)), int(m_pbounds.group(2))) != exp_pbounds:
                got = f"{m_pbounds.group(1)}..{m_pbounds.group(2)}" if m_pbounds else "missing"
                problems.append(
                    format_issue(
                        rel,
                        pt_line,
                        f"`caliper serve` `--port` bounds are {got}, expected {exp_pbounds[0]}..{exp_pbounds[1]}",
                    )
                )
            m_pdef = re.search(r"default is `?(\d+)`?", pt_meaning, re.I)
            if m_pdef is None or int(m_pdef.group(1)) != default_port:
                got = m_pdef.group(1) if m_pdef else "missing"
                problems.append(
                    format_issue(rel, pt_line, f"`caliper serve` `--port` default is {got}, expected {default_port}")
                )

        if "--token-file" in serve_opts:
            tk_line, _, tk_meaning = serve_opts["--token-file"]
            m_tbounds = re.search(r"(\d+) to (\d+) characters", tk_meaning)
            exp_tbounds = (serve_src["token_min"], serve_src["token_max"])
            if m_tbounds is None or (int(m_tbounds.group(1)), int(m_tbounds.group(2))) != exp_tbounds:
                got = f"{m_tbounds.group(1)}..{m_tbounds.group(2)}" if m_tbounds else "missing"
                problems.append(
                    format_issue(
                        rel,
                        tk_line,
                        f"`caliper serve` token length bounds are {got}, expected {exp_tbounds[0]}..{exp_tbounds[1]}",
                    )
                )

        if "--allow-control" in serve_opts:
            ctl_line, _, ctl_meaning = serve_opts["--allow-control"]
            doc_exempt = set(re.findall(r"`([a-z][a-z0-9_]*\.[a-z0-9_*]+)`", ctl_meaning))
            exp_exempt = serve_src["interpret_exemptions"]
            assert isinstance(exp_exempt, set)
            if doc_exempt != exp_exempt:
                problems.append(
                    format_issue(
                        rel,
                        ctl_line,
                        f"`caliper serve` read-only interpret exemptions {sorted(doc_exempt)} do not match {HUB_VIEWER_CPP_REL} {sorted(exp_exempt)}",
                    )
                )
            err_forbidden = str(serve_src["err_forbidden"])
            if f"`{err_forbidden}`" not in ctl_meaning:
                problems.append(
                    format_issue(rel, ctl_line, f"`caliper serve` `--allow-control` row missing refusal code `{err_forbidden}`")
                )

        ln_rand, m_rand = find_in_lines(prose, r"random token of (\d+) characters \((\d+) random bytes\)", sec_line)
        exp_rand = (serve_src["random_token_chars"], serve_src["random_token_bytes"])
        if m_rand is None or (int(m_rand.group(1)), int(m_rand.group(2))) != exp_rand:
            got = f"{m_rand.group(1)} chars / {m_rand.group(2)} bytes" if m_rand else "missing"
            problems.append(
                format_issue(
                    rel,
                    ln_rand,
                    f"`caliper serve` random token length is {got}, expected {exp_rand[0]} chars / {exp_rand[1]} bytes",
                )
            )

        expected_producer_url = f"ws://{bind_host}:{default_port}{stream_path}"
        if blocks:
            blk_line, _, blk_lines = blocks[0]
            ln_prod, m_prod = find_in_lines(blk_lines, r"^producers\s+(\S+)", blk_line)
            if m_prod is None or m_prod.group(1) != expected_producer_url:
                got = m_prod.group(1) if m_prod else "missing"
                problems.append(
                    format_issue(
                        rel,
                        ln_prod,
                        f"`caliper serve` example producers URL is `{got}`, expected `{expected_producer_url}`",
                    )
                )

        hub_file_name = str(serve_src["hub_file_name"])
        if find_in_lines(prose, re.escape(f"`{hub_file_name}`"), sec_line)[1] is None:
            problems.append(format_issue(rel, sec_line, f"`caliper serve` missing hub file name `{hub_file_name}`"))

        hub_file_env = str(serve_src["hub_file_env"])
        if find_in_lines(prose, re.escape(f"`{hub_file_env}`"), sec_line)[1] is None:
            problems.append(format_issue(rel, sec_line, f"`caliper serve` missing environment variable `{hub_file_env}`"))

        hub_file_mode = str(serve_src["hub_file_mode"])
        ln_mode, m_mode = find_in_lines(prose, r"mode `(0[0-7]{3})`", sec_line)
        if m_mode is None or m_mode.group(1) != hub_file_mode:
            got = m_mode.group(1) if m_mode else "missing"
            problems.append(
                format_issue(rel, ln_mode, f"`caliper serve` POSIX mode is `{got}`, expected `{hub_file_mode}`")
            )

        bye_shutdown = str(serve_src["bye_shutdown"])
        ln_bye, m_bye = find_in_lines(prose, r"BYE `([a-z_]+)`", sec_line)
        if m_bye is None or m_bye.group(1) != bye_shutdown:
            got = m_bye.group(1) if m_bye else "missing"
            problems.append(
                format_issue(rel, ln_bye, f"`caliper serve` shutdown BYE reason is `{got}`, expected `{bye_shutdown}`")
            )

        close_code = serve_src["close_going_away"]
        ln_close, m_close = find_in_lines(prose, r"closes them with code (\d+)", sec_line)
        if m_close is None or int(m_close.group(1)) != close_code:
            got = m_close.group(1) if m_close else "missing"
            problems.append(
                format_issue(rel, ln_close, f"`caliper serve` shutdown close code is {got}, expected {close_code}")
            )

        tables = extract_tables(prose)
        found_hub = find_table(tables, ["Key", "Value"])
        if found_hub is None:
            problems.append(format_issue(rel, sec_line, "`caliper serve` missing hub.json `Key | Value` table"))
        else:
            hub_tbl_line, hub_rows = found_hub
            doc_keys: dict[str, tuple[int, str]] = {}
            for r_line, cells in hub_rows:
                if len(cells) < 2:
                    problems.append(format_issue(rel, r_line, "malformed hub.json table row"))
                    continue
                key = strip_backticks(cells[0])
                if key in doc_keys:
                    problems.append(format_issue(rel, r_line, f"duplicate hub.json key `{key}`"))
                    continue
                doc_keys[key] = (r_line, cells[1])

            hub_json_keys = serve_src["hub_json_keys"]
            assert isinstance(hub_json_keys, list)
            expected_keys = set(hub_json_keys)
            doc_key_set = set(doc_keys)
            missing_keys = sorted(expected_keys - doc_key_set)
            extra_keys = sorted(doc_key_set - expected_keys)
            if missing_keys:
                problems.append(
                    format_issue(
                        rel,
                        hub_tbl_line,
                        f"`caliper serve` hub.json table omits key(s) from {HUB_CPP_REL}: {', '.join(missing_keys)}",
                    )
                )
            if extra_keys:
                problems.append(
                    format_issue(
                        rel,
                        hub_tbl_line,
                        f"`caliper serve` hub.json table lists key(s) absent from {HUB_CPP_REL}: {', '.join(extra_keys)}",
                    )
                )
            if "version" in doc_keys:
                v_line, v_val = doc_keys["version"]
                expected_ver = str(serve_src["hub_json_version"])
                if strip_backticks(v_val) != expected_ver:
                    problems.append(
                        format_issue(
                            rel,
                            v_line,
                            f"`caliper serve` hub.json `version` is `{v_val}`, expected `{expected_ver}`",
                        )
                    )
            if "stream_url" in doc_keys:
                s_line, s_val = doc_keys["stream_url"]
                expected_stream_tpl = f"`ws://{bind_host}:<port>{stream_path}`"
                if expected_stream_tpl not in s_val:
                    problems.append(
                        format_issue(
                            rel,
                            s_line,
                            f"`caliper serve` hub.json `stream_url` row missing `{expected_stream_tpl}`",
                        )
                    )

    return problems


def check(root: pathlib.Path) -> list[str]:
    resolved = root.resolve()
    if not resolved.is_dir() or not (resolved / "docs").is_dir():
        raise SourceError(f"{root} is not the repository root")

    texts = {rel: read_required(resolved, rel) for rel in REQUIRED_FILES}

    env_map = parse_env_gen_h(texts[ENV_GEN_H_REL])
    versions = parse_versions_toml(texts[VERSIONS_TOML_REL])
    cli_h = parse_cli_h(texts[CLI_H_REL])
    cli_cpp = parse_cli_cpp(texts[CLI_CPP_REL])
    status_map, manifest_kinds = parse_loader_and_manifest(texts[LOADER_CPP_REL], texts[MANIFEST_CPP_REL])
    embed_files = parse_embed_template_cmake(texts[EMBED_TEMPLATE_CMAKE_REL])
    hello_manifest = parse_hello_manifest(texts[HELLO_MANIFEST_REL])
    cli_build = parse_cli_build(texts[CLI_BUILD_H_REL], texts[CLI_BUILD_CPP_REL], env_map, texts[HELLO_CMAKE_REL])
    host_info = parse_host_info(
        texts[HOST_VERSION_H_REL],
        texts[ABI_H_REL],
        texts[NEGOTIATION_CPP_REL],
        resolved / SERVICES_DIR_REL,
    )
    shot_cpp = parse_shot_cpp(texts[SHOT_CPP_REL])
    serve_src = parse_serve_sources(
        texts[HUB_H_REL],
        texts[HUB_CPP_REL],
        texts[HUB_VIEWER_CPP_REL],
        texts[DISCOVERY_POSIX_REL],
        texts[LIVE_NET_H_REL],
        texts[MAIN_CPP_REL],
        env_map,
    )

    problems = check_instrument_commands(
        texts[INSTRUMENT_DOC_REL],
        cli_h,
        cli_cpp,
        status_map,
        manifest_kinds,
        embed_files,
        hello_manifest,
        cli_build,
        versions,
        host_info,
    )
    problems.extend(
        check_shot_and_serve_commands(
            texts[SHOT_SERVE_DOC_REL],
            cli_h,
            shot_cpp,
            serve_src,
        )
    )
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2],
        help="repository root (default: parent of tools/)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify command reference pages against source (default mode)",
    )
    args = parser.parse_args(argv)
    _ = args.check

    try:
        problems = check(args.root)
    except SourceError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    for problem in problems:
        print(problem)
    if problems:
        print(f"{len(problems)} problem(s) in command references")
        return 1
    print("Command references verified: instrument-commands.md and shot-and-serve-commands.md match source")
    return 0


if __name__ == "__main__":
    sys.exit(main())
