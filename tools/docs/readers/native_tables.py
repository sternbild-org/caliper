"""Read native reference tables from C++ declarations in the supplied tree.

Each call owns its input text and reports missing or unsupported declarations
with ValueError. No native code runs and calls share no mutable state.
"""

import json
import re
import shlex
from decimal import Decimal
from pathlib import Path

from tools.boundaries.native_source import STRING_LITERAL, strip_comments
from tools.docs.readers import Table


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
    match = re.search(rf'\b{declaration}\s*=\s*(\{{(?:{STRING_LITERAL.pattern}|[^";])*\}})\s*;', text)
    if not match:
        raise ValueError(f"missing or invalid initializer for {declaration}")

    def punctuation(token):
        if token[0].startswith('"'):
            return token[0]
        return "[" if token[0] == "{" else "]"

    # A comma after the last element is valid in a C++ initializer.
    data = re.sub(STRING_LITERAL.pattern + r"|,\s*\}|[{}]", punctuation, match[1])
    return json.loads(data)


def modes(root: Path, *, file_values: bool) -> Table:
    header = "src/core/commands/permissions.h"
    settings = "src/app/builder/agent_settings.cpp"
    text = source(root, settings)
    names = initializer(text, r"const char\s*\*\s*names\[\]")
    labels = initializer(text, r"const char\s*\*\s*words\[\]")
    if names != members(source(root, header), "AgentMode") or len(labels) != len(names):
        raise ValueError(f"{settings}: names and words must pair each AgentMode in {header}")
    if file_values:
        columns = ("File Value", "Label")
        return Table(columns, list(zip(names, labels)), [header, settings], code=columns)
    return Table(("Mode",), [(label,) for label in labels], [header, settings])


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
    limits = dict(re.findall(r"constexpr\s+std::(?:size_t|int64_t)\s+k(\w+)\s*=\s*([^;]+);",
                             source(root, implementation)))
    options = body(source(root, header), r"struct\s+ContextBundleOptions")
    defaults = dict(re.findall(r"(?:int|std::size_t)\s+(\w+)\s*=\s*([^;]+);", options))
    rows = []
    for key, value in limits.items():
        # Each row groups the limits for one part of the context bundle.
        if key == "FragmentBytes":
            bound = f"{byte_size(value)}, at most {int(limits['MaxOtherPanels']):,} other panels"
        elif key == "SourceBytes":
            bound = (f"{byte_size(value)} each, at most {int(limits['MaxRoots']):,} sources, "
                     f"{int(limits['TableRows']):,} table rows or {int(limits['TensorValues']):,} tensor values per sample")
        elif key == "SelectionBytes":
            bound = f"{byte_size(value)}, {int(limits['SelectionRows']):,} rows"
        else:
            continue
        rows.append((key.removesuffix("Bytes"), bound))
    dimensions = f"{int(defaults['render_width'])} by {int(defaults['render_height'])}"
    rows.append(("Render", f"{byte_size(defaults['max_image_bytes'])}, {dimensions}"))
    return Table(("Part", "Bound"), rows, [implementation, header])


def regions(root: Path) -> Table:
    layout = "src/app/builder/builder_pane_layout.h"
    chat = "src/app/builder/chat_display.h"
    palette = "src/app/builder/builder_pane_edits.cpp"
    header = source(root, layout)
    rectangles = body(header, r"struct\s+BuilderPaneLayout")
    metrics = body(header, r"struct\s+BuilderPaneMetrics")
    column = body(source(root, chat), r"struct\s+ChatColumnInput")
    primitives = body(source(root, palette), r"std::vector<Primitive>\s+all\s*=")
    choices = identifiers(primitives.replace("Primitive::", ""))

    def defaults(text):
        floats = re.findall(r"float\s+(\w+)\s*=\s*(\d+(?:\.\d+)?)f?;", text)
        return {key: Decimal(value) for key, value in floats}

    def percent(share):
        return f"{(share * 100).normalize():f} %"

    sizes = defaults(metrics)
    # The blueprint page divides one column between Properties and the chat.
    upper_share = defaults(column)["upper_share"]
    rows = []
    for declaration in re.findall(r"\bBlueprintRect\s+([^;]+);", rectangles):
        for member in identifiers(declaration):
            # The column rectangles contain the individual regions.
            if member.endswith("_column"):
                continue
            region, size = member.capitalize(), "—"
            if member == "primitives":
                scene = "with" if "scene" in choices else "without"
                size = f"{len(choices)} rows {scene} scene"
            elif member == "strip_rect":
                lines = sizes["strip_min_h"] / sizes["line"]
                region = "Blueprint text"
                size = f"{percent(sizes['strip_share'])} of the center height, at least {lines:g} lines"
            elif member == "properties":
                size = f"{percent(upper_share)} of the right column with Chat open"
            elif member == "chat_rect":
                region = "Side chat"
                size = f"{percent(1 - upper_share)} of the right column"
            rows.append((region, size))
    return Table(("Region", "Default Size"), rows, [layout, chat, palette])


def providers(root: Path) -> Table:
    header = "src/runtime/catalog_providers/catalog_providers.h"
    text = source(root, header)
    fields = body(text, r"struct\s+CatalogProviders")
    sources = [header]
    headers = {}
    for include in re.findall(r'^#include\s+"([^"]+_catalog\.h)"', text, re.MULTILINE):
        path = f"src/{include}"
        sources.append(path)
        declaration = source(root, path)
        for name in re.findall(r"\bclass\s+(\w+)\s*:\s*public\s+caliper_builder::CatalogProvider\b", declaration):
            headers[name] = path, declaration

    rows = []
    for name in re.findall(r"std::shared_ptr<(\w+)>\s+\w+\s*;", fields):
        if name not in headers:
            raise ValueError(f"{header}: missing provider declaration for {name}")
        path, declaration = headers[name]
        implementation = Path(path).with_suffix(".cpp")
        if not (root / implementation).is_file():
            raise ValueError(f"{name}: missing {implementation}")
        limit = "—"
        if match := re.search(r"std::uint64_t\s+max_view_bytes\s*=\s*([^;]+);", declaration):
            limit = f"{byte_size(match[1])} per view"
        elif match := re.search(r"int\s+refresh_ms\s*=\s*(\d+);", declaration):
            limit = f"{match[1]} ms between updates"
        rows.append((implementation.as_posix(), name, limit))
    return Table(("Provider File", "Class", "Default Limit"), rows, sources, code={"Provider File", "Class"})


def read(name: str, root: Path) -> Table:
    if name == "bundle bounds":
        return bundle_bounds(root)
    if name == "regions":
        return regions(root)
    if name == "runtime providers":
        return providers(root)
    if name == "mode labels" or name == "modes":
        return modes(root, file_values=name == "mode labels")
    if name == "builtin presets":
        path = "src/agent/acp/agents.cpp"
        presets = initializer(source(root, path), r"std::vector<AgentPreset>\s+presets")
        rows = [(title, shlex.join(argv)) for _, title, argv, _ in presets]
        return Table(("Agent", "Launch Command"), rows, [path], code={"Launch Command"})
    if name == "mnist exemplars":
        path = "src/runtime/loading/workspace_loading.cpp"
        guides = initializer(source(root, path), r"DemoGuide\s+mnist_guides\[\]")
        return Table(("Exemplar",), [(title,) for _, (title, _, _) in guides], [path])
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
        labels = initializer(source(root, path), r"const char\s*\*\s*kSectionNames\[\d*\]")
        return Table(("Section",), [(label,) for label in labels], [path])
    if name == "session states":
        path = "src/compute/live/live_source.h"
        states = members(source(root, path), "SessionState")
        return Table(("Session State",), [(state,) for state in states], [path], code={"Session State"})
    raise ValueError(f"unknown native table {name!r}")
