"""Read native reference tables from C++ declarations in the supplied tree.

Each call owns its input text and reports missing or unsupported declarations
with ValueError. No native code runs and calls share no mutable state.
"""

import json
import re
import shlex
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


def read(name: str, root: Path) -> Table:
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
