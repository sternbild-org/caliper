"""Read option fields and public calls from C++ headers without a compiler.

Each call reads its own source text. An unsupported declaration raises ValueError.
"""

import re
from pathlib import Path

from tools.boundaries.check_test_design import (
    CHAR_LITERAL,
    CPP_STRING,
    balanced_end,
    split_top_level,
)
from tools.boundaries.native_source import strip_comments
from tools.docs.readers import Table


def _end(code, start):
    end = balanced_end(code, start, code[start], "}" if code[start] == "{" else ")")
    if end is None:
        raise ValueError("unterminated C++ declaration")
    return end


def _fields(text, source, owner):
    code = strip_comments(text)
    rows = []
    # Embed documents the option family. A named table covers one struct.
    pattern = r"^struct\s+(\w+Options)\s*(?::\s*(?:public\s+)?(\w+)\s*)?\{"
    for match in re.finditer(pattern, code, re.M):
        name, base = match.groups()
        if owner and name != owner:
            continue
        label = f"{name} : {base}" if base else name
        body = code[match.end():_end(code, match.end() - 1)]
        *declarations, rest = split_top_level(body, ";")
        if rest.strip():
            raise ValueError(f"{source}: incomplete field in {name}: {rest.strip()}")
        for declaration in declarations:
            if not declaration.strip():
                continue
            field, initializer, value = declaration.partition("=")
            member = re.fullmatch(r"([\w:]+(?:<.*>)?\*?)\s+(\w+)", " ".join(field.split()))
            if not member or (initializer and not value.strip()):
                raise ValueError(f"{source}: unknown field in {name}: {declaration.strip()}")
            kind, key = member.groups()
            default = value.strip()
            if not default:
                # C++ default construction leaves an optional disengaged and a
                # string, vector or function empty. Other types need a value.
                if kind.startswith("std::optional<"):
                    default = "unset"
                elif kind == "std::string" or kind.startswith(("std::vector<", "std::function<")):
                    default = "empty"
                else:
                    raise ValueError(f"{source}: no default for {name}::{key}")
            row = (key, kind, default)
            rows.append(row if owner else (label, *row))
            # A struct name labels its group of fields once, in declaration order.
            label = ""
    if not rows:
        raise ValueError(f"{source}: no fields for {owner or 'option structs'}")
    columns = (f"Field in `{owner}`", "Type", "Default") if owner else ("Struct", "Field", "Type", "Default")
    return Table(columns, rows, [source], code=set(columns) - {"Struct"})


def _declarations(text, owner, section):
    """Yield direct public declarations, without nested classes or function bodies."""
    # Some implementations give the name of an unused parameter in a comment.
    text = re.sub(r"/\*(\w+)\*/(?=\s*[,)])", r"\1", text)
    code = strip_comments(text)
    # Keep source positions for the section headings. Braces in literals do not
    # start or end a body.
    for literal in (CPP_STRING, CHAR_LITERAL):
        code = literal.sub(lambda m: " " * len(m[0]), code)
    scope = rf"class\s+{owner}" if owner else r"namespace\s+caliper::adapters"
    match = re.search(rf"\b{scope}\s*\{{", code)
    if not match:
        raise ValueError(f"missing {owner or 'adapter namespace'}")
    body = code[match.end():_end(code, match.end() - 1)]
    region = range(len(body))
    if section:
        # Core has separate canvas and live stream attachment sections.
        original = text[match.end():match.end() + len(body)]
        heading = re.search(rf"// -+ {section} -+(.+?)(?=// -+ |\Z)", original, re.S)
        if not heading:
            raise ValueError(f"missing {section} section")
        region = range(*heading.span(1))

    public = not owner
    start = pos = 0
    token = re.compile(r"\b(public|protected|private)\s*:|[;{(]")
    while edge := token.search(body, pos):
        pos = _end(body, edge.start()) + 1 if edge[0] in ("(", "{") else edge.end()
        if edge[0] == "(":
            # A default argument can contain braces.
            continue
        if edge[1]:
            public = edge[1] == "public"
        elif public and edge.start() in region:
            yield " ".join(body[start:edge.start()].split())
        start = pos


def _calls(text, owner="", *, constructor=False, section=""):
    # Only the platform wrapper comparison includes constructors in the public instance interface.
    for declaration in _declarations(text, owner, section):
        if "(" not in declaration or declaration.endswith(("= delete", "= default")):
            continue
        opening = declaration.index("(")
        head = declaration[:opening].strip().removeprefix("inline ").removeprefix("explicit ")
        if head.startswith(("~", "static ")) or head.endswith("operator="):
            continue
        if head == owner:
            if not constructor:
                continue
            result, name = "", owner
        elif head.startswith("operator "):
            result, name = head.removeprefix("operator "), head
        else:
            result, name = head.rsplit(" ", 1)
        arguments = []
        params = declaration[opening + 1:_end(declaration, opening)]
        for param in split_top_level(params, ",") if params.strip() else ():
            arg = re.search(r"[\s*&](\w+)\s*$", param.partition("=")[0])
            if not arg:
                raise ValueError(f"unknown parameter in {declaration}")
            arguments.append(arg[1])
        yield f"{name}({', '.join(arguments)})", result


def read(name: str, root: Path) -> Table:
    operation, _, target = name.partition(" ")
    header, _, owner = target.partition(" ")
    if not header.isidentifier() or (owner and not owner.isidentifier()):
        raise ValueError(f"unknown C++ table {name!r}")
    source = Path(f"sdk/cpp/include/caliper/{header}.hpp")
    sources = [source]
    if operation == "fields":
        return _fields((root / source).read_text(encoding="utf-8"), source, owner)
    if operation == "methods" and owner:
        columns = (f"Method on `{owner}`", "Return Type")
        rows = list(_calls((root / source).read_text(encoding="utf-8"), owner))
    elif operation == "attachments" and owner:
        columns = ("Attachment Call",)
        calls = _calls((root / source).read_text(encoding="utf-8"), owner, section="Live stream attachment")
        rows = [(f"{owner.lower()}.{call}",) for call, _ in calls if call.startswith("attach")]
    elif operation == "entry_points" and not owner:
        columns = ("Entry Point",)
        source = Path(f"sdk/instrument/include/caliper/adapters/{header}.hpp")
        sources = [source]
        rows = [(call,) for call, _ in _calls((root / source).read_text(encoding="utf-8"))]
    elif operation == "members" and owner:
        columns = ("Member",)
        folder = root / "sdk/instrument/platform"
        sources = [p.relative_to(root) for p in sorted(folder.glob(f"{header}_*.hpp"))]
        rows = []
        for path in sources:
            calls = _calls((root / path).read_text(encoding="utf-8"), owner, constructor=True)
            members = [(call,) for call, _ in calls]
            if not members:
                raise ValueError(f"{path}: no instance calls for {owner}")
            if rows and members != rows:
                raise ValueError(f"{owner} calls differ between {sources[0]} and {path}")
            rows = members
    else:
        raise ValueError(f"unknown C++ table {name!r}")
    if not rows:
        raise ValueError(f"no public calls for {name!r}")
    return Table(columns, rows, sources, code=columns)
