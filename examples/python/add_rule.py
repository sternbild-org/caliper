"""Add a rule under the file lock. Report file and JSON errors to the caller.

A second save keeps both the original mode and a single copy of the rule.

>>> import tempfile
>>> with tempfile.TemporaryDirectory() as folder:
...     path = pathlib.Path(folder) / "settings.json"
...     _ = path.write_text('{"version": 1, "modes": {"chat": "ask"}}')
...     add_rule(path, rule)
...     add_rule(path, rule)
...     saved = json.loads(path.read_text())
>>> saved == {"version": 1, "modes": {"chat": "ask"}, "rules": [rule]}
True
"""

# --8<-- [start:script]
import fcntl
import json
import os
import pathlib
import tempfile

rule = {"agent": "mcp", "command": "run.action:save_checkpoint"}


def add_rule(path, rule):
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


if __name__ == "__main__":
    path = pathlib.Path.home() / "Library/Application Support/Caliper/agent-permissions.json"
    add_rule(path, rule)
# --8<-- [end:script]
