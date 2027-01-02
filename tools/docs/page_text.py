"""Separate Markdown prose and examples for the documentation checks.

The caller supplies the text of one page. Both results retain the source line
numbers. The example check reports a fence without a delimiter at the end.
"""

import re

FENCE_RE = re.compile(r"^(`{3,}|~{3,})")


def is_page(path: str) -> bool:
    return path.startswith("docs/") and path.endswith(".md")


def split_page(text: str):
    """Separate prose from physical fences. Keep original line numbers for diagnostics."""
    lines = text.splitlines()
    start = 0
    if lines and lines[0].strip() == "---":
        for idx in range(1, len(lines)):
            if lines[idx].strip() in ("---", "..."):
                start = idx + 1
                break
    outside = {}
    fences = []
    numbered = iter(enumerate(lines[start:], start + 1))
    for number, line in numbered:
        # SuperFences accepts fences nested in lists and admonitions.
        content = line.lstrip()
        opening = FENCE_RE.match(content)
        if not opening:
            outside[number] = line
            continue
        delimiter = opening[1]
        indent = line[:len(line) - len(content)]
        info = content[opening.end():].split()
        language = info[0] if info else "none"
        for end, body_line in numbered:
            closing = FENCE_RE.fullmatch(body_line.strip())
            if closing and closing[1].startswith(delimiter):
                fences.append((number, indent, language, lines[number:end - 1]))
                break
        else:
            # An unclosed fence hides the rest of the page. The example check reports it.
            fences.append((number, indent, language, None))
    return outside, fences


def outside_fences(text: str) -> list[tuple[int, str]]:
    """Return [(line_no, line)] outside frontmatter and fenced code blocks."""
    outside, _ = split_page(text)
    return list(outside.items())
