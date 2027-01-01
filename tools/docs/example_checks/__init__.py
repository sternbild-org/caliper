"""Load the validators for inline examples without a second list of languages.

Each module declares LANGUAGES and validate(fence, root). A module that
needs a resource can provide validator(stack) to create that function
for one check. Return True for a checked body, False for an unclassified
body, or raise ValueError for a fault.
For a recipe, False marks a block with an unchecked Caliper CLI call.
A recipe keeps its state after validation. No validator executes page text.
"""

from contextlib import ExitStack, contextmanager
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


@contextmanager
def validators():
    """Keep one owner per language and close its resources after both scans."""
    with ExitStack() as stack:
        checks = {}
        for info in iter_modules(__path__, __name__ + "."):
            module = import_module(info.name)
            validate = module.validator(stack) if hasattr(module, "validator") else module.validate
            for language in module.LANGUAGES:
                if language in checks:
                    raise ValueError(f"{language} has two example validators")
                checks[language] = validate
        yield checks
