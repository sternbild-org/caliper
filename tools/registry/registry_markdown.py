"""Format single-line cells for the tables extension of Python-Markdown."""

import html
import re


def md_code(text: str) -> str:
    """A code span protects its pipes. A backslash inside it is literal."""
    value = " ".join(str(text).split())
    if "`" not in value:
        return f"`{value}`"
    # A longer delimiter cannot close on a run of backticks in the value.
    fence = "`" * (1 + max(map(len, re.findall(r"`+", value))))
    return f"{fence} {value} {fence}"


def md_markup(text: str) -> str:
    """Escape separators in prose but keep spans with equal backtick delimiters intact."""
    return re.sub(r"(?<!`)(`+)(?!`).*?(?<!`)\1(?!`)|\|",
                  lambda match: match[0] if match[1] else r"\|", " ".join(text.split()))


def md_cell(text: str) -> str:
    """Escape HTML and table separators in a text cell."""
    return md_markup(html.escape(str(text), quote=False))
