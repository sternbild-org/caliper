"""Compare C++ reference signatures with declarations in the public headers.

The comparison reads text only. It checks names, parameters, qualifiers and
defaults, but cannot prove that a caller compiles or that a function runs.
"""

import re

from tools.boundaries.check_test_design import CHAR_LITERAL, CPP_STRING, balanced_end
from tools.boundaries.native_source import strip_comments

LANGUAGES = {"cpp"}


def _declarations(body):
    """An unmarked C++ fence must contain only prototypes."""
    text = re.sub(r"//[^\n]*", "", body).strip()
    if not text.endswith(";"):
        raise ValueError(f"unsupported C++ form (expected a prototype list): {text}")
    declarations = [" ".join(part.split()) for part in text[:-1].split(";")]
    prototype = re.compile(r"(?:template <.+> )?[\w:<>, &*]+ \w[\w:]*\(.*\)(?: const)?(?: noexcept)?")
    for declaration in declarations:
        if not prototype.fullmatch(declaration):
            raise ValueError(f"unsupported C++ declaration: {declaration}")
    return declarations


def header_declarations(header):
    """Keep signatures in namespaces and types. Skip function bodies and initializers."""
    text = strip_comments(header)
    # Ignore braces in literals but preserve the original default arguments.
    code = CPP_STRING.sub(lambda m: " " * len(m[0]), text)
    code = CHAR_LITERAL.sub(lambda m: " " * len(m[0]), code)
    scope = re.compile(r"\b(?:namespace|class|struct|union)\s+[\w: ]+\s*\{|[({]")
    start = pos = 0
    while match := scope.search(code, pos):
        pos = match.end()
        if match[0] not in ("(", "{"):
            continue
        end = balanced_end(code, match.start(), match[0], ")" if match[0] == "(" else "}")
        if end is None:
            raise ValueError("unterminated C++ declaration")
        if match[0] == "{":
            yield text[start:pos]
            start = end
        pos = end + 1
    yield text[start:]


def _matches(declaration, headers):
    # Reference pages qualify members when they mix them with free functions.
    member = re.search(r" (\w+)::(?=\w+\()", declaration)
    if member:
        owner = re.escape(member[1])
        definition = re.search(
            rf"^[ \t]*((?:class|struct|union)\s+(?:CALIPER_CPP_API\s+)?{owner}\b[^;{{}}]*)\{{",
            headers, re.M,
        )
        if not definition:
            raise ValueError(f"missing C++ owner {owner} for {declaration}")
        form = " ".join(definition[1].split())
        if not re.fullmatch(rf"(?:class|struct) (?:CALIPER_CPP_API )?{owner}", form):
            raise ValueError(f"unsupported C++ owner: {form}")
        end = balanced_end(headers, definition.end() - 1, "{", "}")
        if end is None:
            raise ValueError(f"unterminated C++ owner: {form}")
        headers = headers[definition.end():end]
        declaration = declaration.replace(member[0], " ", 1)
    # A header can supply the definition immediately after the signature.
    signature = r"\s+".join(map(re.escape, declaration.split()))
    return re.search(r"^[ \t]*(?:inline |CALIPER_CPP_API )?" + signature + r"\s*[;{]", headers, re.M)


def validate(fence, root):
    declarations = _declarations(fence.body)
    folder = root / "sdk/cpp/include/caliper"
    headers = "\n".join(
        part for path in folder.rglob("*.hpp")
        for part in header_declarations(path.read_text(encoding="utf-8"))
    )
    for declaration in declarations:
        if not _matches(declaration, headers):
            raise ValueError(f"no matching signature in {folder.relative_to(root)}: {declaration}")
    return True
