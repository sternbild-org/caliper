"""Read native reference tables from C++ declarations in the supplied tree.

Each call owns its input text and reports missing or unsupported declarations
with ValueError. No native code runs and calls share no mutable state.
"""

import json
import re
import shlex
import tomllib
from pathlib import Path

from tools.boundaries.native_source import STRING_LITERAL, strip_comments
from tools.docs.readers import Table
from tools.docs.readers.registry import active


def source(root: Path, path: str) -> str:
    return strip_comments((root / path).read_text(encoding="utf-8"))


def body(text: str, declaration: str) -> str:
    match = re.search(rf"\b{declaration}\s*\{{([^{{}}]+)\}}\s*;", text)
    if not match:
        raise ValueError(f"missing or invalid {declaration}")
    return match[1].strip()


def identifiers(text: str) -> list[str]:
    if not re.fullmatch(r"\w+(?:\s*,\s*\w+)*\s*,?", text):
        raise ValueError(f"expected identifiers, got {text!r}")
    return [member.strip() for member in text.removesuffix(",").split(",")]


def members(text: str, name: str) -> list[str]:
    try:
        return identifiers(body(text, rf"enum\s+class\s+{name}"))
    except ValueError as error:
        raise ValueError(f"{name}: {error}") from error


def initializer(text: str, declaration: str) -> list:
    """Read nested lists of string literals. Only punctuation outside strings changes."""
    # The file-scope tables start at the left margin. Local initializers describe individual calls.
    match = re.search(rf'^{declaration}\s*=\s*(\{{(?:{STRING_LITERAL.pattern}|[^";])*\}})\s*;', text, re.M)
    if not match:
        raise ValueError(f"missing or invalid initializer for {declaration}")

    def punctuation(token):
        if token[0].startswith('"'):
            return token[0]
        return "[" if token[0] == "{" else "]"

    # A comma after the last element is valid in a C++ initializer.
    data = re.sub(STRING_LITERAL.pattern + r"|,\s*\}|[{}]", punctuation, match[1])
    return json.loads(data)


def byte_size(expression: str) -> str:
    """Format integer byte counts, including products and binary shifts."""
    expression = re.sub(r"std::uint64_t\((\d+)\)", r"\1", expression)
    match = re.fullmatch(r"(\d+)u?(?:\s*(\*|<<)\s*(\d+))?", expression.strip())
    if not match:
        raise ValueError(f"unsupported byte count {expression!r}")
    value = int(match[1])
    if match[2] == "*":
        value *= int(match[3])
    elif match[2] == "<<":
        value <<= int(match[3])
    # Preserve the exact count when a size is not a whole binary unit.
    if value and value % (1 << 20) == 0:
        return f"{value >> 20:,} MiB"
    if value and value % (1 << 10) == 0:
        return f"{value >> 10:,} KiB"
    return f"{value:,} bytes"


def bundle_bounds(root: Path) -> Table:
    implementation = "src/core/session/context_bundle.cpp"
    header = "src/core/session/context_bundle.h"
    registry, entries = active(root, "limits")
    # Only the file-scope constants set the limits for the whole bundle.
    limits = dict(re.findall(
        r"^constexpr\s+std::(?:size_t|int64_t)\s+k(FragmentBytes|SourceBytes|MaxOtherPanels|MaxRoots|TableRows|TensorValues)"
        r"\s*=\s*([^;]+);", source(root, implementation), re.M,
    ))
    options = body(source(root, header), r"struct\s+ContextBundleOptions")
    defaults = dict(re.findall(r"int\s+(render_width|render_height)\s*=\s*(\d+);", options))
    dimensions = f"{defaults['render_width']} by {defaults['render_height']}"
    selection = entries["context_bundle_max_selection_bytes"]["value"]
    count = entries["context_bundle_max_selection_rows"]["value"]
    image = entries["context_bundle_max_image_bytes"]["value"]
    # Each row groups the limits for one part of the context bundle.
    rows = [
        ("Fragment", f"{byte_size(limits['FragmentBytes'])}, at most {int(limits['MaxOtherPanels']):,} other panels"),
        ("Source", f"{byte_size(limits['SourceBytes'])} each, at most {int(limits['MaxRoots']):,} sources, "
                   f"{int(limits['TableRows']):,} table rows or {int(limits['TensorValues']):,} tensor values per sample"),
        ("Selection", f"{byte_size(str(selection))}, {count:,} rows"),
        ("Render", f"{byte_size(str(image))}, {dimensions}"),
    ]
    return Table(("Part", "Bound"), rows, [implementation, header, registry])


def read(name: str, root: Path) -> Table:
    if name == "agent presets":
        path = "src/agent/acp/agents.cpp"
        presets = initializer(source(root, path), r"const std::vector<AgentPreset>\s+presets")
        rows = [(title, shlex.join(argv)) for _, title, argv, _ in presets]
        return Table(("Agent", "Launch Command"), rows, [path], code={"Launch Command"})
    if name == "bundle bounds":
        return bundle_bounds(root)
    if name == "mnist exemplars":
        folder = root / "examples/mnist/instruments"
        manifests = sorted(folder.glob("*/*.caliper.toml"))
        if not manifests:
            raise ValueError(f"{folder}: missing MNIST instrument manifests")
        rows = [(tomllib.loads(path.read_text(encoding="utf-8"))["instrument"]["name"],) for path in manifests]
        return Table(("Exemplar",), rows, [path.relative_to(root) for path in manifests])
    if name == "resource uris":
        path = "src/agent/mcp/resources.h"
        declarations = re.findall(
            r"constexpr\s+const char\s*\*\s*k\w+Uri(Prefix)?\s*=\s*([^;]+);", source(root, path)
        )
        if not declarations:
            raise ValueError(f"{path}: missing resource URIs")
        rows = [(json.loads(uri) + ("<path>" if prefix else ""),) for prefix, uri in declarations]
        return Table(("URI",), rows, [path], code={"URI"})
    if name == "target kinds":
        path = "src/core/session/context_bundle.h"
        kinds = members(source(root, path), "WidgetTargetKind")
        return Table(("Target Kind",), [(kind,) for kind in kinds], [path], code={"Target Kind"})
    if name == "sections":
        path = "src/app/pages/landing_screen.cpp"
        labels = initializer(source(root, path), r"constexpr const char\s*\*\s*kSectionNames\[\d*\]")
        return Table(("Section",), [(label,) for label in labels], [path])
    if name == "session states":
        path = "src/compute/live/discovery.h"
        states = members(source(root, path), "SessionState")
        return Table(("Session State",), [(state,) for state in states], [path], code={"Session State"})
    raise ValueError(f"unknown native table {name!r}")
