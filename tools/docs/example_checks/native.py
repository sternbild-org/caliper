"""Compare C++ reference signatures with declarations in the public headers.

The comparison reads text only. It checks names, parameters, qualifiers and
defaults, but cannot prove that a caller compiles or that a function runs.
"""

import re

LANGUAGES = {"cpp"}


def _declarations(body):
    """Accept lists of prototypes. Leave calls, definitions and class outlines to their authors."""
    text = re.sub(r"//[^\n]*", "", body).strip()
    if not text.endswith(";"):
        return []
    declarations = [" ".join(part.split()) for part in text[:-1].split(";")]
    if not all(re.fullmatch(r"(?:template <.+> )?[\w:<>, &*]+ \w[\w:]*\(.*\)(?: const)?(?: noexcept)?", decl)
               for decl in declarations):
        return []
    return declarations


def _matches(declaration, headers):
    # Reference pages qualify members when they mix them with free functions.
    member = re.search(r" (\w+)::(?=\w+\()", declaration)
    if member:
        owner = re.escape(member[1])
        headers = "\n".join(re.findall(
            rf"^class (?:CALIPER_CPP_API )?{owner} \{{(.*?)^\}};", headers, re.M | re.S
        ))
        declaration = declaration.replace(member[0], " ", 1)
    # A header can supply the definition immediately after the signature.
    signature = r"\s+".join(map(re.escape, declaration.split()))
    return re.search(r"^[ \t]*(?:inline |CALIPER_CPP_API )?" + signature + r"\s*[;{]", headers, re.M)


def validate(fence, root):
    declarations = _declarations(fence.body)
    if not declarations:
        return False
    folder = root / "sdk/cpp/include/caliper"
    headers = "\n".join(path.read_text(encoding="utf-8") for path in folder.rglob("*.hpp"))
    for declaration in declarations:
        if not _matches(declaration, headers):
            raise ValueError(f"no matching signature in {folder.relative_to(root)}: {declaration}")
    return True
