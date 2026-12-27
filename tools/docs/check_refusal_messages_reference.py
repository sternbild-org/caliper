#!/usr/bin/env python3
"""Verify that docs/reference/refusal-messages.md stays bound to C++ sources and registries.

Checks three contracts on docs/reference/refusal-messages.md without building C++:

  1. Every backticked message template in the eight refusal and status tables
     (Negotiation Refusals, Failed Messages, Quarantined Messages, Process
     Messages, Blueprint Refusals, Blueprint Failures, Renderer Selection, and
     Renderer Startup) decomposes into verbatim C++ string literals from the
     owning subsystem files. Code-prefix wrappers such as
     `app.instrument_process_service: ` are verified against registry/codes.toml
     and the owning C++ process-session files before checking the message body.
  2. Contractual inline templates, crash-guard fault descriptions, renderer
     startup examples, and the Linux Vulkan Examples fenced blocks match the
     owning C++ string literals.
  3. The documented Instrument ABI epoch matches CALIPER_ABI_EPOCH in
     sdk/instrument/include/caliper/abi.h and registry/versions.toml, the
     compatibility version example matches kHostVersionStr in
     src/runtime/instrument_host/host_version.h, the blueprint format version
     matches registry/versions.toml, and every refusal code token on the page
     exists in registry/codes.toml.

Usage:
  check_refusal_messages_reference.py [--root <repo_root>] [--check]

Exit codes:
  0: all documented templates, examples, constants, and refusal codes match.
  1: one or more documented entries drifted from source or registries.
  2: invalid repository root, missing required source file, or bad CLI flags.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys
import tomllib

DOC_REL = "docs/reference/refusal-messages.md"
ABI_HEADER_REL = "sdk/instrument/include/caliper/abi.h"
HOST_VERSION_REL = "src/runtime/instrument_host/host_version.h"
CODES_REGISTRY_REL = "registry/codes.toml"
COMMANDS_REGISTRY_REL = "registry/commands.toml"
VERSIONS_REGISTRY_REL = "registry/versions.toml"

CODE_PREFIX_SOURCES = (
    "src/runtime/instrument_host/instrument_loader.cpp",
    "src/runtime/instrument_process/platform/surface_mac.mm",
    "src/runtime/instrument_process/platform/surface_linux.cpp",
)

SECTION_SOURCES: dict[str, tuple[str, ...]] = {
    "Negotiation Refusals": (
        "src/runtime/instrument_host/negotiation.cpp",
        "src/runtime/instrument_host/instrument_loader.cpp",
        "src/runtime/instrument_process/platform/surface_mac.mm",
        "src/runtime/instrument_process/platform/surface_linux.cpp",
    ),
    "Failed Messages": (
        "src/runtime/instrument_host/instrument_manifest.cpp",
        "src/runtime/instrument_host/instrument_loader.cpp",
        ABI_HEADER_REL,
    ),
    "Quarantined Messages": (
        "src/runtime/instrument_host/instrument_loader.cpp",
        "src/core/jobs/job_system.cpp",
    ),
    "Process Messages": (
        "src/runtime/instrument_host/instrument_loader.cpp",
        "src/runtime/instrument_process/platform/surface_mac.mm",
        "src/runtime/instrument_process/platform/surface_linux.cpp",
        "src/app/api/process_start.cpp",
        "src/app/application/instruments.cpp",
    ),
    "Blueprint Refusals": (
        "src/runtime/instrument_host/negotiation.cpp",
        "src/runtime/instrument_host/instrument_loader.cpp",
    ),
    "Blueprint Failures": (
        "src/runtime/instrument_host/instrument_loader.cpp",
        "src/runtime/instrument_host/instrument_blueprint.cpp",
    ),
    "Renderer Selection": (
        "src/runtime/renderer/renderer_factory.cpp",
        "src/runtime/renderer/platform/backend.h",
        "src/runtime/renderer/platform/backend_linux.cpp",
        "src/runtime/renderer/platform/backend_mac.cpp",
        "src/runtime/renderer/platform/backend_win.cpp",
        "src/runtime/renderer/platform/backend_unsupported.cpp",
        "src/protocol/env_gen.h",
    ),
    "Renderer Startup": (
        "src/runtime/renderer/renderer_factory.cpp",
        "src/runtime/renderer/platform/backend.h",
        "src/runtime/renderer/platform/backend_linux.cpp",
        "src/app/application/application.cpp",
        "src/app/shot.cpp",
        "src/runtime/embed/embed_core.cpp",
    ),
}

LINUX_VULKAN_EXAMPLE_SECTION = "Linux Vulkan Examples"
LINUX_VULKAN_EXAMPLE_SOURCES = (
    "src/runtime/embed/embed_core.cpp",
    "src/runtime/renderer/renderer_factory.cpp",
    "src/runtime/renderer/platform/backend_linux.cpp",
    "src/runtime/renderer/host_renderer.h",
    "src/protocol/env_gen.h",
)

# Each entry is (inline code token in docs, C++ template to verify, owning C++ files).
# When multiple files are listed, every listed file must carry the literal(s).
INLINE_CONTRACTS: tuple[tuple[str, str, tuple[str, ...]], ...] = (
    (
        "Version {version} in {folder} is used instead.",
        "Version {version} in {folder} is used instead.",
        ("src/runtime/instrument_host/instrument_loader.cpp",),
    ),
    (
        "restart Caliper to reload",
        "restart Caliper to reload",
        ("src/app/pages/landing_screen.cpp",),
    ),
    (
        ".caliper-data.toml",
        ".caliper-data.toml",
        ("src/runtime/instrument_host/instrument_loader.h",),
    ),
    (
        "An instrument written as a blueprint opens as a page, which this version of Caliper does not draw yet.",
        "An instrument written as a blueprint opens as a page, which this version of Caliper does not draw yet.",
        ("src/runtime/instrument_host/instrument_loader.h",),
    ),
    (
        "SIGSEGV (invalid memory access)",
        "SIGSEGV (invalid memory access)",
        ("src/core/platform/fault_text.h",),
    ),
    (
        "SIGBUS (bad memory alignment/mapping)",
        "SIGBUS (bad memory alignment/mapping)",
        ("src/core/platform/fault_text.h",),
    ),
    (
        "SIGFPE (arithmetic fault)",
        "SIGFPE (arithmetic fault)",
        ("src/core/platform/fault_text.h",),
    ),
    (
        "SIGILL (illegal instruction)",
        "SIGILL (illegal instruction)",
        ("src/core/platform/fault_text.h",),
    ),
    (
        "signal",
        "signal",
        ("src/core/platform/fault_text.h",),
    ),
    (
        "SEH exception 0x%08lX",
        "SEH exception 0x%08lX",
        ("src/core/platform/crash_guard_win.cpp",),
    ),
    (
        "C++ exception (non-std type)",
        "C++ exception (non-std type)",
        (
            "src/core/platform/crash_guard_posix.cpp",
            "src/core/platform/crash_guard_win.cpp",
        ),
    ),
    (
        "C++ exception: <what()>",
        "C++ exception: ",
        (
            "src/core/platform/crash_guard_posix.cpp",
            "src/core/platform/crash_guard_win.cpp",
        ),
    ),
    (
        "no Metal device",
        "no Metal device",
        ("src/runtime/renderer/platform/metal_renderer_mac.mm",),
    ),
    (
        "no Vulkan loader",
        "no Vulkan loader",
        ("src/runtime/renderer/platform/vulkan_renderer_win.cpp",),
    ),
    (
        "no Vulkan device with a graphics queue",
        "no Vulkan device with a graphics queue",
        ("src/runtime/renderer/platform/vulkan_renderer_win.cpp",),
    ),
    (
        "ImGui's Metal backend did not start",
        "ImGui's Metal backend did not start",
        ("src/runtime/renderer/platform/metal_renderer_mac.mm",),
    ),
    (
        "GLFW could not create a window",
        "GLFW could not create a window",
        ("src/app/application/application.cpp",),
    ),
)

# Renderer startup examples join up to 7 C++ string literals (prefix + "the " +
# renderer name + message + env var + suffix + ")").
MAX_LITERAL_PARTS = 8

# Single-character literals that C++ concatenations in refusal builders actually emit.
ALLOWED_SINGLE_CHARS = frozenset({" ", ".", ":", ")"})

# Dotted manifest fields whose leading segment matches a prefix in registry/codes.toml.
MANIFEST_DOTTED_KEYS = frozenset(
    {
        "instrument.kind",
        "instrument.id",
        "instrument.name",
        "instrument.version",
        "instrument.blueprint",
        "data.schema",
    }
)
FILE_EXTS = frozenset({"cpp", "h", "hpp", "mm", "md", "toml", "json", "py", "dylib", "so", "dll", "v1"})

CPP_TOKEN_RE = re.compile(
    r"""
    (?P<line_comment>//[^\n]*)
    | (?P<block_comment>/\*[\s\S]*?\*/)
    | (?P<raw_string>R"(?P<raw_delim>[A-Za-z0-9_]*)\([\s\S]*?\)(?P=raw_delim)")
    | (?P<num>\b0[xXbB][0-9A-Fa-f']+\b|\b\d[\d']*(?:\.[\d']*)?)
    | (?P<char_lit>'(?:\\.|[^'\\\n])*')
    | (?P<str_lit>"(?:\\[\s\S]|[^"\\\n])*")
    | (?P<ws>\s+)
    | (?P<other>[^\s/"'R0-9]+|.)
    """,
    re.VERBOSE,
)

CPP_ESCAPES = {
    '"': '"',
    "'": "'",
    "\\": "\\",
    "n": "\n",
    "r": "\r",
    "t": "\t",
    "a": "\a",
    "b": "\b",
    "f": "\f",
    "v": "\v",
    "?": "?",
}

ATX_RE = re.compile(r"^\s{0,3}(#{1,6})[ \t]+(.*?)(?:[ \t]+#+)?[ \t]*$")
FENCE_RE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")
INLINE_CODE_RE = re.compile(r"(?<!`)`([^`\n]+)`(?!`)")
CODE_CELL_RE = re.compile(r"^`([^`\n]+)`$")
ITALIC_NOTE_RE = re.compile(r"^_\(.+\)_$")
TABLE_SEP_CELL_RE = re.compile(r"^:?-{2,}:?$")
PLACEHOLDER_RE = re.compile(r"\{[A-Za-z0-9_]+\}")
CODE_PREFIX_RE = re.compile(r"^([a-z][a-z0-9_]*\.[a-z][a-z0-9_]*):\s+(.*)$")
DOTTED_CODE_RE = re.compile(r"^([a-z][a-z0-9_]*)\.([a-z][a-z0-9_]*)$")
ABI_EPOCH_DEF_RE = re.compile(r"^\s*#define\s+CALIPER_ABI_EPOCH\s+(\d+)\b", re.M)
HOST_VERSION_DEF_RE = re.compile(r'\bkHostVersionStr\s*=\s*"([^"]+)"')
DOC_EPOCH_RE = re.compile(r"\(epoch (\d+)\)")
DOC_HOST_VERSION_RE = re.compile(r"semver strings such as `([0-9]+\.[0-9]+\.[0-9]+)`")
DOC_BP_LINE_RE = re.compile(r"`caliper_blueprint = (\d+)`")
DOC_BP_READS_RE = re.compile(r"Caliper App reads \(`(\d+)`\)")
DOC_BP_VERSION_RE = re.compile(r"reads version `(\d+)`")


class SourceError(Exception):
    """Raised when the repository root or a required source file is missing or unreadable."""


def unescape_cpp_string(raw: str) -> str:
    """Decode standard C++ escape sequences inside a string literal body."""
    out: list[str] = []
    idx = 0
    length = len(raw)
    while idx < length:
        ch = raw[idx]
        if ch != "\\" or idx + 1 >= length:
            out.append(ch)
            idx += 1
            continue
        nxt = raw[idx + 1]
        if nxt == "\n":
            idx += 2
        elif nxt in CPP_ESCAPES:
            out.append(CPP_ESCAPES[nxt])
            idx += 2
        elif nxt == "x":
            end = idx + 2
            while end < length and raw[end] in "0123456789abcdefABCDEF":
                end += 1
            if end > idx + 2:
                out.append(chr(int(raw[idx + 2 : end], 16) & 0xFF))
                idx = end
            else:
                out.append("\\x")
                idx += 2
        elif nxt in "01234567":
            end = idx + 1
            while end < length and end < idx + 4 and raw[end] in "01234567":
                end += 1
            out.append(chr(int(raw[idx + 1 : end], 8) & 0xFF))
            idx = end
        else:
            out.append(nxt)
            idx += 2
    return "".join(out)


def extract_cpp_string_literals(source: str) -> set[str]:
    """Extract all decoded C++ string literals, concatenating adjacent string literals."""
    literals: set[str] = set()
    pending: list[str] = []
    for match in CPP_TOKEN_RE.finditer(source):
        kind = match.lastgroup
        if kind == "str_lit":
            pending.append(unescape_cpp_string(match.group(0)[1:-1]))
        elif kind in ("ws", "line_comment", "block_comment"):
            continue
        else:
            if pending:
                literals.add("".join(pending))
                pending.clear()
    if pending:
        literals.add("".join(pending))
    return literals


def can_compose_from_literals(
    segment: str,
    literals: set[str],
    max_parts: int = MAX_LITERAL_PARTS,
) -> bool:
    """Return True when segment is an exact concatenation of up to max_parts C++ literals."""
    if not segment:
        return True
    if segment in literals:
        return True
    candidates = [
        lit
        for lit in literals
        if lit
        and len(lit) <= len(segment)
        and (len(lit) >= 2 or lit in ALLOWED_SINGLE_CHARS)
        and lit in segment
    ]
    if not candidates:
        return False
    by_first: dict[str, list[str]] = {}
    for lit in candidates:
        by_first.setdefault(lit[0], []).append(lit)
    target_len = len(segment)
    inf = max_parts + 1
    best = [inf] * (target_len + 1)
    best[0] = 0
    for pos in range(target_len):
        used = best[pos]
        if used >= max_parts:
            continue
        for lit in by_first.get(segment[pos], ()):
            end = pos + len(lit)
            if end <= target_len and segment.startswith(lit, pos):
                if used + 1 < best[end]:
                    best[end] = used + 1
    return best[target_len] <= max_parts


def split_template_segments(template: str) -> list[str]:
    """Split a documented template on `{placeholder}` tokens and return non-empty segments."""
    return [seg for seg in PLACEHOLDER_RE.split(template) if seg]


def code_to_cpp_const(code: str) -> str:
    """Convert a dotted refusal code like `app.instrument_process_service` to its C++ constant."""
    return "k" + "".join(part.capitalize() for part in re.split(r"[._]", code) if part)


def split_table_row(line: str) -> list[str]:
    """Split one Markdown table line into stripped cell strings."""
    inner = line.strip()
    if inner.startswith("|"):
        inner = inner[1:]
    if inner.endswith("|"):
        inner = inner[:-1]
    return [cell.replace(r"\|", "|").strip() for cell in re.split(r"(?<!\\)\|", inner)]


def required_source_files() -> tuple[str, ...]:
    """Return every C++ and registry source path required relative to repository root."""
    ordered: list[str] = [
        DOC_REL,
        ABI_HEADER_REL,
        HOST_VERSION_REL,
        CODES_REGISTRY_REL,
        COMMANDS_REGISTRY_REL,
        VERSIONS_REGISTRY_REL,
        *CODE_PREFIX_SOURCES,
        *LINUX_VULKAN_EXAMPLE_SOURCES,
    ]
    for paths in SECTION_SOURCES.values():
        ordered.extend(paths)
    for _, _, paths in INLINE_CONTRACTS:
        ordered.extend(paths)
    return tuple(dict.fromkeys(ordered))


def read_text_file(root: pathlib.Path, rel: str) -> str:
    """Read a required UTF-8 file relative to root, raising SourceError if absent."""
    path = root / rel
    if not path.is_file():
        raise SourceError(f"missing required file: {rel}")
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        raise SourceError(f"cannot read {rel}: {exc}") from exc


def load_toml_file(root: pathlib.Path, rel: str) -> dict:
    """Parse a required TOML registry file relative to root."""
    text = read_text_file(root, rel)
    try:
        return tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        raise SourceError(f"invalid TOML in {rel}: {exc}") from exc


def parse_markdown_doc(
    text: str,
) -> tuple[
    set[str],
    list[tuple[str, int, str]],
    list[tuple[str, list[tuple[int, str]]]],
    list[tuple[int, str]],
    list[str],
]:
    """Parse headings, refusal tables, fenced blocks, and non-fence lines from the reference page."""
    seen_sections: set[str] = set()
    table_entries: list[tuple[str, int, str]] = []
    fenced_blocks: list[tuple[str, list[tuple[int, str]]]] = []
    prose_lines: list[tuple[int, str]] = []
    parse_problems: list[str] = []

    current_section = ""
    fence_char: str | None = None
    fence_len = 0
    fence_lines: list[tuple[int, str]] = []
    table_state = "idle"
    table_msg_col: int | None = None

    for line_no, line in enumerate(text.splitlines(), 1):
        if fence_char is not None:
            stripped = line.lstrip()
            if stripped.startswith(fence_char * fence_len) and stripped.strip(fence_char).strip() == "":
                fenced_blocks.append((current_section, fence_lines))
                fence_char = None
                fence_len = 0
                fence_lines = []
            else:
                fence_lines.append((line_no, line))
            continue

        fm = FENCE_RE.match(line)
        if fm:
            marker = fm.group(1)
            fence_char = marker[0]
            fence_len = len(marker)
            fence_lines = []
            table_state = "idle"
            table_msg_col = None
            continue

        prose_lines.append((line_no, line))
        hm = ATX_RE.match(line)
        if hm:
            current_section = hm.group(2).strip()
            seen_sections.add(current_section)
            table_state = "idle"
            table_msg_col = None
            continue

        stripped = line.strip()
        if stripped.startswith("|") and stripped.endswith("|") and stripped.count("|") >= 2:
            if current_section not in SECTION_SOURCES:
                continue
            cells = split_table_row(stripped)
            if table_state == "idle":
                found_col = None
                for idx, header in enumerate(cells):
                    if "message" in header.lower():
                        found_col = idx
                        break
                if found_col is None:
                    parse_problems.append(
                        f"{DOC_REL}:{line_no}: table in `{current_section}` has no Message column"
                    )
                    table_state = "skip"
                else:
                    table_msg_col = found_col
                    table_state = "expect_sep"
            elif table_state == "expect_sep":
                if cells and all(TABLE_SEP_CELL_RE.fullmatch(cell) for cell in cells):
                    table_state = "rows"
                else:
                    parse_problems.append(
                        f"{DOC_REL}:{line_no}: expected Markdown table separator in `{current_section}`"
                    )
                    table_state = "skip"
            elif table_state == "rows":
                if table_msg_col is not None and table_msg_col < len(cells):
                    table_entries.append((current_section, line_no, cells[table_msg_col]))
                else:
                    parse_problems.append(
                        f"{DOC_REL}:{line_no}: table row in `{current_section}` is missing its message cell"
                    )
        else:
            table_state = "idle"
            table_msg_col = None

    return seen_sections, table_entries, fenced_blocks, prose_lines, parse_problems


def check_refusal_messages(root: pathlib.Path) -> list[str]:
    """Validate docs/reference/refusal-messages.md against C++ sources and registries."""
    root = root.resolve()
    if not (root / "docs").is_dir():
        raise SourceError(f"{root} is not the repository root")

    sources: dict[str, str] = {}
    for rel in required_source_files():
        sources[rel] = read_text_file(root, rel)

    codes_data = load_toml_file(root, CODES_REGISTRY_REL)
    commands_data = load_toml_file(root, COMMANDS_REGISTRY_REL)
    versions_data = load_toml_file(root, VERSIONS_REGISTRY_REL)

    code_prefixes = {
        key for key in (codes_data.get("prefixes") or {}) if isinstance(key, str)
    }
    code_entries = {
        key for key in (codes_data.get("entries") or {}) if isinstance(key, str)
    }
    command_names = {
        row["name"]
        for row in (commands_data.get("commands") or [])
        if isinstance(row, dict) and isinstance(row.get("name"), str)
    }

    abi_match = ABI_EPOCH_DEF_RE.search(sources[ABI_HEADER_REL])
    if not abi_match:
        raise SourceError(f"CALIPER_ABI_EPOCH definition not found in {ABI_HEADER_REL}")
    abi_epoch = int(abi_match.group(1))

    host_ver_match = HOST_VERSION_DEF_RE.search(sources[HOST_VERSION_REL])
    if not host_ver_match:
        raise SourceError(f"kHostVersionStr definition not found in {HOST_VERSION_REL}")
    host_version = host_ver_match.group(1)

    versions_entries = versions_data.get("entries") or {}
    bp_entry = versions_entries.get("blueprint_format")
    if not isinstance(bp_entry, dict) or not isinstance(bp_entry.get("value"), int):
        raise SourceError(f"entries.blueprint_format.value missing in {VERSIONS_REGISTRY_REL}")
    blueprint_format = bp_entry["value"]

    abi_reg_entry = versions_entries.get("abi_epoch")
    if not isinstance(abi_reg_entry, dict) or not isinstance(abi_reg_entry.get("value"), int):
        raise SourceError(f"entries.abi_epoch.value missing in {VERSIONS_REGISTRY_REL}")
    registry_abi_epoch = abi_reg_entry["value"]

    literals_by_file: dict[str, set[str]] = {}
    for rel, text in sources.items():
        if rel.endswith((".h", ".hpp", ".cpp", ".mm")):
            literals_by_file[rel] = extract_cpp_string_literals(text)

    def combined_literals(rels: tuple[str, ...]) -> set[str]:
        merged: set[str] = set()
        for rel in rels:
            merged.update(literals_by_file[rel])
        return merged

    seen_sections, table_entries, fenced_blocks, prose_lines, problems = parse_markdown_doc(
        sources[DOC_REL]
    )

    # 1. Verify every expected refusal table section exists and has checked rows.
    rows_per_section: dict[str, int] = {name: 0 for name in SECTION_SOURCES}
    section_literals = {name: combined_literals(paths) for name, paths in SECTION_SOURCES.items()}

    for section in SECTION_SOURCES:
        if section not in seen_sections:
            problems.append(f"{DOC_REL}:1: missing expected section heading `{section}`")

    for section, line_no, cell in table_entries:
        rows_per_section[section] += 1
        if ITALIC_NOTE_RE.fullmatch(cell):
            continue
        cm = CODE_CELL_RE.fullmatch(cell)
        if not cm:
            problems.append(
                f"{DOC_REL}:{line_no}: expected backticked template in `{section}`, got `{cell}`"
            )
            continue
        template = cm.group(1)
        pm = CODE_PREFIX_RE.fullmatch(template)
        if pm:
            code, template = pm.group(1), pm.group(2)
            if code not in code_entries:
                problems.append(
                    f"{DOC_REL}:{line_no}: refusal code prefix `{code}` not found in {CODES_REGISTRY_REL}"
                )
            cpp_const = code_to_cpp_const(code)
            for rel in CODE_PREFIX_SOURCES:
                if cpp_const not in sources[rel] or ": " not in literals_by_file[rel]:
                    problems.append(
                        f"{DOC_REL}:{line_no}: code prefix `{code}` ({cpp_const} + `: `) not found in {rel}"
                    )

        segments = split_template_segments(template)
        lits = section_literals[section]
        for seg in segments:
            if not can_compose_from_literals(seg, lits):
                problems.append(
                    f"{DOC_REL}:{line_no}: template segment {seg!r} in `{section}` does not match C++ literals"
                )

    for section, count in rows_per_section.items():
        if section in seen_sections and count == 0:
            problems.append(f"{DOC_REL}:1: section `{section}` has no parsed table rows")

    # 2. Verify contractual inline templates and literals.
    inline_locations: dict[str, int] = {}
    for line_no, line in prose_lines:
        for match in INLINE_CODE_RE.finditer(line):
            inline_locations.setdefault(match.group(1), line_no)

    for doc_token, cpp_template, rels in INLINE_CONTRACTS:
        if doc_token not in inline_locations:
            problems.append(
                f"{DOC_REL}:1: expected contractual inline literal `{doc_token}` is missing from page"
            )
            continue
        line_no = inline_locations[doc_token]
        segments = split_template_segments(cpp_template)
        for rel in rels:
            for seg in segments:
                if not can_compose_from_literals(seg, literals_by_file[rel]):
                    problems.append(
                        f"{DOC_REL}:{line_no}: inline literal segment {seg!r} not found in {rel}"
                    )

    # 3. Verify Linux Vulkan Examples fenced code blocks.
    example_literals = combined_literals(LINUX_VULKAN_EXAMPLE_SOURCES)
    if LINUX_VULKAN_EXAMPLE_SECTION not in seen_sections:
        problems.append(
            f"{DOC_REL}:1: missing expected section heading `{LINUX_VULKAN_EXAMPLE_SECTION}`"
        )
    else:
        checked_examples = 0
        for section, block_lines in fenced_blocks:
            if section != LINUX_VULKAN_EXAMPLE_SECTION:
                continue
            for line_no, raw_line in block_lines:
                example = raw_line.strip()
                if not example:
                    continue
                checked_examples += 1
                if not can_compose_from_literals(example, example_literals):
                    problems.append(
                        f"{DOC_REL}:{line_no}: Linux Vulkan example {example!r} does not match C++ literals"
                    )
        if checked_examples == 0:
            problems.append(
                f"{DOC_REL}:1: section `{LINUX_VULKAN_EXAMPLE_SECTION}` has no fenced example lines"
            )

    # 4. Verify Instrument ABI epoch, host compatibility version, and blueprint format version.
    epoch_hits = 0
    host_ver_hits = 0
    bp_hits = 0
    for line_no, line in prose_lines:
        for match in DOC_EPOCH_RE.finditer(line):
            epoch_hits += 1
            documented_epoch = int(match.group(1))
            if documented_epoch != abi_epoch:
                problems.append(
                    f"{DOC_REL}:{line_no}: documented Instrument ABI epoch {documented_epoch} "
                    f"does not match CALIPER_ABI_EPOCH ({abi_epoch}) in {ABI_HEADER_REL}"
                )
            if documented_epoch != registry_abi_epoch:
                problems.append(
                    f"{DOC_REL}:{line_no}: documented Instrument ABI epoch {documented_epoch} "
                    f"does not match entries.abi_epoch ({registry_abi_epoch}) in {VERSIONS_REGISTRY_REL}"
                )
        for match in DOC_HOST_VERSION_RE.finditer(line):
            host_ver_hits += 1
            if match.group(1) != host_version:
                problems.append(
                    f"{DOC_REL}:{line_no}: documented host compatibility version `{match.group(1)}` "
                    f"does not match kHostVersionStr (`{host_version}`) in {HOST_VERSION_REL}"
                )
        for pattern in (DOC_BP_LINE_RE, DOC_BP_READS_RE, DOC_BP_VERSION_RE):
            for match in pattern.finditer(line):
                bp_hits += 1
                if int(match.group(1)) != blueprint_format:
                    problems.append(
                        f"{DOC_REL}:{line_no}: documented blueprint format version {match.group(1)} "
                        f"does not match entries.blueprint_format ({blueprint_format}) in {VERSIONS_REGISTRY_REL}"
                    )

    if epoch_hits == 0:
        problems.append(f"{DOC_REL}:1: Instrument ABI `(epoch <N>)` reference not found")
    if host_ver_hits == 0:
        problems.append(f"{DOC_REL}:1: host compatibility version example not found")
    if bp_hits == 0:
        problems.append(f"{DOC_REL}:1: blueprint format version reference not found")

    # 5. Verify every refusal code token referenced on the page exists in registry/codes.toml.
    codes_checked = 0
    for line_no, line in prose_lines:
        for match in INLINE_CODE_RE.finditer(line):
            token = match.group(1).strip()
            dm = DOTTED_CODE_RE.fullmatch(token)
            if not dm:
                continue
            prefix, rhs = dm.group(1), dm.group(2)
            if token in command_names or token in MANIFEST_DOTTED_KEYS or rhs in FILE_EXTS:
                continue
            if prefix in code_prefixes:
                codes_checked += 1
                if token not in code_entries:
                    problems.append(
                        f"{DOC_REL}:{line_no}: refusal code `{token}` not found in {CODES_REGISTRY_REL}"
                    )

    if codes_checked == 0:
        problems.append(f"{DOC_REL}:1: no refusal code tokens found to verify against {CODES_REGISTRY_REL}")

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
        help="verify refusal-messages.md against C++ sources and registries (default)",
    )
    args = parser.parse_args(argv)
    try:
        problems = check_refusal_messages(args.root)
    except SourceError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    for problem in problems:
        print(problem)
    if problems:
        print(f"{len(problems)} problem(s) in refusal messages reference")
        return 1
    print(
        "Refusal messages reference verified: all templates, inline literals, examples, "
        "versions, and refusal codes match source"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
