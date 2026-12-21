"""Replace literal registry copies with generated references, one source area at a time.

Run from the source root. The migration reads the original capture patterns
and stages no file. Each selected source must still match its registry entry.
"""

from __future__ import annotations

import argparse
import ast
import collections
from decimal import Decimal
import json
from pathlib import Path
import re
import subprocess
import sys
import tomllib

from registry_limits import reference, markers

REGISTRY = Path("registry/limits.toml")
# The other modules have simultaneous changes to ownership or end events.
RESERVED = (
    "src/compute/device/",
    "src/compute/live/",
    "src/compute/producer/",
    "src/core/session/event",
    "src/core/commands/command_table.cpp",
    "src/core/commands/queue.",
    "src/core/session/command_server.",
    "src/agent/mcp/app_client.",
    "src/agent/mcp/server.",
    "src/agent/mcp/loopback_http.",
    "src/app/api/api_server.",
    "src/app/builder/app_session.",
    "sdk/python/caliper/agent/caliper_api.py",
    "sdk/python/caliper/agent/loop.py",
    "src/app/builder/approval",
    "src/app/main.cpp",
    "src/app/application/",
    "sdk/c/include/caliper/live.h",
)
EXTERNAL = {
    "api_approval_wait_ms",
    "mcp_command_approval_timeout_ms",
    "agent_api_call_timeout_s",
}
# Single-file hosts and the codec fixtures must work without a package import.
SELF_CONTAINED = {
    "loader_host.py",
    "_interpret_protocol.py",
    "_intervention_protocol.py",
}


def expression(key, match, file):
    """Find the numeric expression. Retain unit conversions and type boundaries."""
    line = match[0]
    if key == "py_series_retained_ring" and "4096" in line:
        return None
    if "value" in match.groupdict():
        a, b = match.span("value")
        if line[b - match.start() :].startswith(".0"):
            b += 2
        if key == "agent_ollama_keep_alive":
            return a - 1, b + 1
        if key == "demo_probe_output_cap_bytes" and "1024" in line:
            return a, match.end() - 1
        if file.endswith((".cpp", ".h", ".mm")):
            b += len(re.match(r"[uUlLfF]*", match.string[b:])[0])
        return a, b
    if line.startswith("#define "):
        return match.start() + line.index("("), match.end()
    if key in {"agent_api_image_max_bytes", "py_interp_admission_overhead_bytes"}:
        if "=" not in line:
            return match.start(), match.start() + len("512_000_000")
    if key == "web_docs_embed_ready_deadline_ms":
        return match.start() + line.index("30_000"), match.end() - 1
    if key == "py_net_shutdown_wait_s":
        return match.start() + line.index("2"), match.end() - 1
    if key == "py_default_rate_hz" and "/" in line:
        return match.start() + line.index("60"), match.end()
    if "{" in line:
        return match.start() + line.index("{") + 1, match.end() - 2
    start = max(line.find("="), line.find(":") if file.endswith(".ts") else -1)
    if start >= 0:
        return match.start() + start + 1 + len(line[start + 1 :]) - len(
            line[start + 1 :].lstrip()
        ), match.start() + len(line.rstrip(";,"))
    raise ValueError((key, file, line))


def add_import(file, text):
    if file.suffix == ".py":
        nodes = ast.parse(text).body
        start = next(
            n
            for n in nodes
            if not (isinstance(n, ast.Expr) and isinstance(n.value, ast.Constant))
            and not (isinstance(n, ast.ImportFrom) and n.module == "__future__")
        )
        offset = sum(map(len, text.splitlines(True)[: start.lineno - 1]))
        level = "." * (len(file.parts) - 3)
        inc = f"from {level} import _limits_gen as _limits\n"
        if file.name.startswith("_wire_"):
            text = text.replace("if __package__:\n", "if __package__:\n    " + inc, 1)
            return text.replace(
                "else:\n",
                'else:\n    _limits = _sys.modules[__name__.rpartition(".")[0] + "._limits_gen"]\n',
                1,
            )
    elif file.suffix == ".ts":
        first = re.search(
            r"^(?:import |export |const |type |class |function )", text, re.M
        )
        offset = first.start() if first else 0
        inc = (
            "import * as limits from '"
            + "../" * (len(file.parts) - 3)
            + ("" if len(file.parts) > 3 else "./")
            + "limits.gen';\n"
        )
    else:
        directive = re.search(r"^#(?:include|import) ", text, re.M)
        offset = (
            directive.start()
            if directive
            else text.index("\n", text.index("#pragma once")) + 1
        )
        inc = '#include "protocol/limits.gen.h"\n'
        if str(file) == "src/compute/gfx/gfx.h":
            offset = text.index("\n", text.index("#include <caliper/tensor.h>")) + 1
        if str(file).startswith("sdk/cpp/include/"):
            inc = "#include <caliper/limits.gen.hpp>\n"
    return text[:offset] + inc + text[offset:]


def migrate(prefix):
    original = REGISTRY.read_text()
    if "src/protocol/net/net_sender.h".startswith(tuple(prefix)):
        for duplicate in ("py_net_max_control_per_conn", "py_netio_max_poll_ms"):
            original = re.sub(
                r"(?ms)^\[limit\." + duplicate + r"\].*?^\]\n\n", "", original
            )
    if "src/core/stores/duckdb_sizing.h".startswith(tuple(prefix)):
        # A memory rule and the thread count share an initializer.
        for kind in ("Metrics", "Artifacts", "Data"):
            pattern = r"(k" + kind + r"DuckDBLimits.+?,\\s\*)[0-9]+(\\};)"
            original = re.sub(
                pattern,
                lambda m: m[1] + "caliper_limits::kDuckdb" + kind + "Threads" + m[2],
                original,
            )
    data = tomllib.loads(original)["limit"]
    sources = {}
    changes = collections.defaultdict(dict)
    embedded = collections.defaultdict(list)
    index = collections.defaultdict(list)
    for key, x in data.items():
        if x["status"] != "active" or "value" not in x or key in EXTERNAL:
            continue
        for copy in x.get("copies", []):
            name = copy["file"]
            if not name.startswith(tuple(prefix)) or name.startswith(RESERVED):
                continue
            file = Path(name)
            if file not in sources:
                sources[file] = file.read_text()
            text = sources[file]
            match = re.search(copy["pattern"], text, re.M)
            if not match:
                raise ValueError((key, name))
            if (
                file.suffix == ".luau"
                or file.name in SELF_CONTAINED
                or file.name == "live_net.h"
            ):
                a = text.rfind("\n", 0, match.start()) + 1
                b = text.index("\n", match.end()) + 1
                symbol = re.search(r"(?:#define |local )?([A-Z][A-Z_0-9]+)", match[0])[
                    1
                ]
                section = ""
                if file.name == "live_net.h" and a > text.index("PROTOCOL 3.2 DRAFT:"):
                    section = "v32"
                embedded[file, section].append(a)
                binding = (
                    "{ file = "
                    + json.dumps(name)
                    + ", name = "
                    + json.dumps(symbol)
                    + (', section = "v32"' if section else "")
                    + " }"
                )
                replacement = ""
            else:
                span = expression(key, match, name)
                if span is None:
                    continue
                a, b = span
                binding = json.dumps(name)
                replacement = reference(name, key)
                if (
                    key in ("py_net_pump_poll_ms", "py_net_pump_idle_ms")
                    and file.suffix == ".py"
                    and file.name == "_net.py"
                ):
                    replacement += " / 1000"
                if key == "py_net_wait_connected_s" and file.suffix == ".hpp":
                    replacement = "static_cast<int>(" + replacement + " * 1000)"
                if key in (
                    "live_controls_result_show_s",
                    "live_controls_notice_show_s",
                ):
                    replacement = "static_cast<uint64_t>(" + replacement + ")"
            if (a, b) in changes[file]:
                raise ValueError((file, key, text[a:b], changes[file][a, b]))
            changes[file][a, b] = replacement
            index[key].append((copy, binding))
    for file, edits in changes.items():
        text = sources[file]
        local = False
        for (owner, section), positions in embedded.items():
            if file == owner:
                local = True
                begin, end = markers(str(file), section)
                a = min(positions)
                edits[a, a] = begin + "\n" + end + "\n"
        for (a, b), new in sorted(edits.items(), reverse=True):
            if not new and b - a > len(text[a:].splitlines()[0]) + 1:
                raise ValueError(file)
            text = text[:a] + new + text[b:]
        if not local:
            text = add_import(file, text)
        if file.suffix == ".py":
            ast.parse(text)
        file.write_text(text)
    for key, items in index.items():
        start = original.index("[limit." + key + "]")
        pos = original.index("copies = [", start)
        end = original.index("\n]", pos) + 2
        copies = original[pos:end].splitlines()
        if len(copies) != len(data[key]["copies"]) + 2:
            raise ValueError(key)
        remove = [c for c, _ in items]
        lines = [
            l for l, c in zip(copies[1:-1], data[key]["copies"]) if c not in remove
        ]
        bindings = list(dict.fromkeys(b for _, b in items))
        decl = "bindings = [\n" + "".join("    " + b + ",\n" for b in bindings) + "]"
        if "bindings" in data[key]:
            pos = original.index("bindings = [", start)
            decl = (
                original[pos : original.index("\n]", pos)]
                + "\n"
                + decl.split("\n", 1)[1]
            )
        remaining = "\ncopies = [\n" + "\n".join(lines) + "\n]" if lines else ""
        original = original[:pos] + decl + remaining + original[end:]
        value = data[key]["value"]
        if isinstance(value, str) and " " in value:
            number, unit = value.split()
            scale = {
                "MiB": 1 << 20,
                "KiB": 1 << 10,
                "MB": 10**6,
                "s": 1000,
                "days": 86400,
            }
            actual = int(Decimal(number) * scale[unit])
            original = original[:start] + original[start:].replace(
                "value = " + json.dumps(value), "value = " + str(actual), 1
            )
    if any(p.name.startswith("_wire_") for p in changes):
        wire = Path("sdk/python/caliper/_wire.py")
        line = '    _limits_gen = _load_sibling("_limits_gen")'
        if line not in wire.read_text():
            wire.write_text(
                wire.read_text().replace(
                    "    _codes_gen =", line + "\n    _codes_gen ="
                )
            )
    if Path("sdk/cpp/include/caliper/caliper.hpp") in changes:
        package = Path("cmake/CaliperPackage.cmake")
        target = '    "${CMAKE_SOURCE_DIR}/sdk/cpp/include/caliper/caliper.hpp"'
        package.write_text(
            package.read_text().replace(
                target, target + "\n" + target.replace("caliper.hpp", "limits.gen.hpp")
            )
        )
    REGISTRY.write_text(original)
    subprocess.run(
        [sys.executable, "tools/registry.py", "--write", "limits"], check=True
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", nargs="+")
    migrate(parser.parse_args().prefix)
