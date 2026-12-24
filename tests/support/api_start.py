"""The arguments that start Caliper API for a test of the real app.

The output of a test goes into a log, and the app prints a token of its own when it gets no file
for it. Thus a test gives the person's session token in a file and reads it there.
"""
import os
from pathlib import Path
import secrets


def new_token_file(path) -> str:
    """Write a new token to ``path``, which only its owner can read, and return the absolute path."""
    file = Path(path).absolute()
    file.unlink(missing_ok=True)
    with os.fdopen(os.open(file, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as out:
        out.write(secrets.token_urlsafe(24) + "\n")
    return str(file)


def api_args(token_file, port=0) -> list[str]:
    """Write a new token to ``token_file``, and return the arguments that start the API with it."""
    return ["--api", "--api-port", str(port), "--api-token-file", new_token_file(token_file)]
