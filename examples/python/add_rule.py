"""Add a rule under the file lock. Report file and JSON errors to the caller.

>>> import json, pathlib, tempfile
>>> from unittest.mock import patch
>>> with tempfile.TemporaryDirectory() as folder, patch("pathlib.Path.home", return_value=pathlib.Path(folder)):
...     path = pathlib.Path(folder) / "Library/Application Support/Caliper/agent-permissions.json"
...     path.parent.mkdir(parents=True)
...     _ = path.write_text('{"version": 1, "modes": {"chat": "ask"}}')
...     run()
...     run()
...     saved = json.loads(path.read_text())
>>> saved["modes"] == {"chat": "ask"} and len(saved["rules"]) == 1
True
"""


def run():
    # --8<-- [start:script]
    import fcntl
    import json
    import os
    import pathlib
    import tempfile

    path = pathlib.Path.home() / "Library/Application Support/Caliper/agent-permissions.json"
    rule = {"agent": "mcp", "command": "run.action:save_checkpoint"}
    with open(f"{path}.lock", "a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        data = json.loads(path.read_text()) if path.exists() else {"version": 1}
        rules = data.setdefault("rules", [])
        if rule not in rules:
            rules.append(rule)
        fd, tmp = tempfile.mkstemp(dir=path.parent)
        with os.fdopen(fd, "w") as f:
            json.dump(data, f, indent=2)
        os.replace(tmp, path)
    # --8<-- [end:script]


if __name__ == "__main__":
    run()
