"""Load the validators for inline examples without a second list of languages.

Each module declares LANGUAGES and validate(fence, root). Return True for a
checked body, False for an unclassified body, or raise ValueError for a fault.
For a recipe, False marks a block with an unchecked Caliper CLI call.
A recipe keeps its state after validation. No validator executes page text.
"""

from dataclasses import dataclass
from importlib import import_module
from pkgutil import iter_modules


@dataclass(frozen=True)
class Fence:
    page: str
    line: int
    language: str
    body: str
    state: str
    unchecked_cli: bool = False

    def location(self):
        return f"{self.page}:{self.line}: {self.language} {self.state}"


def validators():
    """Keep one owner per language, including 'none' for a fence without a label."""
    checks = {}
    for info in iter_modules(__path__, __name__ + "."):
        module = import_module(info.name)
        for language in module.LANGUAGES:
            if language in checks:
                raise ValueError(f"{language} has two example validators")
            checks[language] = module.validate
    return checks
