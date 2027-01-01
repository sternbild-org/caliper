"""Check Mermaid syntax with the same parser as the documentation theme."""

import json
import subprocess
from pathlib import Path

LANGUAGES = {"mermaid"}


def validator(stack):
    """Load Mermaid once for both trees, only if a page contains a diagram."""
    process = None

    def validate(fence, root):
        nonlocal process
        if process is None:
            process = stack.enter_context(subprocess.Popen(
                ["node", Path(__file__).with_suffix(".mjs")],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8",
            ))
        # One JSON line preserves line breaks in the diagram and in the parser error.
        print(json.dumps(fence.body), file=process.stdin, flush=True)
        reply = process.stdout.readline()
        if not reply:
            raise OSError("Mermaid stopped without a result. Run npm ci --prefix tools/docs --ignore-scripts.")
        error = json.loads(reply)
        if error is not None:
            raise ValueError(error)
        return True

    return validate
