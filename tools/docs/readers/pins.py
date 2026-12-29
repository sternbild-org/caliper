"""Identify files that declare dependencies and the scope of automatic updates."""

from __future__ import annotations

import configparser
import json
import tomllib
from fnmatch import fnmatchcase
from pathlib import Path

import yaml
from packaging.requirements import Requirement

from tools.boundaries.git_base import tree_files
from tools.docs.readers import Table


def job_pins(data):
    """Read action references and tool choices, never the commands in a step."""
    for body in [data, data.get("runs", {}), *data.get("jobs", {}).values()]:
        if "runs-on" in body or "container" in body:
            return True
        for step in [body, *body.get("steps", [])]:
            if "@" in step.get("uses", ""):
                return True
            for field in ("env", "with"):
                values = step.get(field, {})
                if not isinstance(values, dict):
                    continue
                for key, value in values.items():
                    selector = key in ("CC", "CXX", "version", "toolchain") or key.endswith(("_VERSION", "-version"))
                    if selector and "${{" not in str(value):
                        return True
    return False


def pin_kind(path: str, source: Path) -> str | None:
    """A lock or manifest contributes one row, regardless of the package count."""
    name = source.name
    if (source.parent.name == "workflows" and path.startswith(".github/workflows/")
            and source.suffix in (".yml", ".yaml")) or name in ("action.yml", "action.yaml"):
        if job_pins(yaml.load(source.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)):
            return "Workflow" if path.startswith(".github/workflows/") else "Action"
    elif name == "CMakePresets.json":
        for preset in json.loads(source.read_text(encoding="utf-8")).get("configurePresets", []):
            for key, value in preset.get("environment", {}).items():
                if key in ("CC", "CXX") and isinstance(value, str) and "$" not in value:
                    return "Compiler"
    elif name == "package-lock.json":
        lock = json.loads(source.read_text(encoding="utf-8"))
        # A fixture can contain only its own project record.
        if any(lock.get("packages", {})) or lock.get("dependencies"):
            return "Lock file"
    elif name in ("Cargo.lock", "uv.lock"):
        return "Lock file"
    elif name == "pyproject.toml":
        data = tomllib.loads(source.read_text(encoding="utf-8"))
        project = data.get("project", {})
        if (data.get("build-system", {}).get("requires") or data.get("dependency-groups")
                or any(project.get(key) for key in ("requires-python", "dependencies", "optional-dependencies"))):
            return "Python"
    elif name.startswith(("requirements", "constraints")) and source.suffix in (".txt", ".lock", ".in"):
        for line in source.read_text(encoding="utf-8").replace("\\\n", " ").splitlines():
            entry = line.split(" --hash", 1)[0].split(" #", 1)[0].strip()
            if entry and not entry.startswith(("#", "-")):
                req = Requirement(entry)
                if req.specifier or req.url:
                    return "Lock file" if source.suffix == ".lock" else "Python"
    elif name == "Cargo.toml":
        cargo = tomllib.loads(source.read_text(encoding="utf-8"))
        sections = [cargo, cargo.get("workspace", {}), *cargo.get("target", {}).values()]
        if any(s.get(key) for s in sections for key in ("dependencies", "dev-dependencies", "build-dependencies")):
            return "Rust"
    elif name == "package.json":
        data = json.loads(source.read_text(encoding="utf-8"))
        if any(data.get(key) for key in ("dependencies", "devDependencies", "optionalDependencies",
                                         "peerDependencies", "overrides", "engines", "packageManager")):
            return "npm"
    elif name.endswith("-version.txt") or name in (".python-version", ".node-version", "rust-toolchain.toml"):
        return "Toolchain"
    elif path in ("registry/demos.toml", "registry/examples.toml", "registry/versions.toml"):
        entries = tomllib.loads(source.read_text(encoding="utf-8"))["entries"]
        if any("commit" in entry or "python_version" in entry for entry in entries.values()):
            return "Example"
        if {"arrow_ipc_library", "libtorch", "luau"}.intersection(entries):
            return "Archive versions"
    return None


def read(name: str, root: Path) -> Table:
    policy = ".github/dependabot.yml"
    rules = {item["package-ecosystem"]: item for item in yaml.safe_load((root / policy).read_text())["updates"]
             if item.get("directory") == "/"}
    if name == "exceptions":
        rows = [(kind, item["dependency-name"], "Selected versions" if "versions" in item else "All versions")
                for kind, rule in sorted(rules.items()) if kind != "gitsubmodule"
                for item in rule.get("ignore", [])]
        return Table(("Ecosystem", "Dependency", "Exclusion"), rows, [policy], code=("Ecosystem", "Dependency"))
    if name == "submodules":
        config = configparser.ConfigParser(interpolation=None)
        config.read(root / ".gitmodules", encoding="utf-8")
        rule = rules.get("gitsubmodule")
        rows = []
        for module in sorted(config[section]["path"] for section in config.sections()):
            automatic = rule is not None and not any(fnmatchcase(module, item["dependency-name"])
                                                     for item in rule.get("ignore", []))
            rows.append((module, "Dependabot" if automatic else "Manual"))
        return Table(("Submodule", "Updater"), rows, [policy, ".gitmodules"], code=("Submodule",))
    if name != "files":
        raise ValueError(f"unknown pin table {name!r}")
    rows = set()
    sources = [policy]
    for path in tree_files(root):
        source = root / path
        if source.is_symlink() or not (kind := pin_kind(path, source)):
            continue
        sources.append(path)
        if kind == "Workflow":
            path = f".github/workflows/*{source.suffix}"
        updater = "Manual"
        if kind in ("Workflow", "Action") and "github-actions" in rules:
            updater = "Dependabot"
        elif path == "pyproject.toml" and "uv" in rules:
            updater = "Dependabot"
        elif kind == "npm" or source.name == "package-lock.json":
            updater = "npm"
        elif kind == "Rust" or source.name == "Cargo.lock":
            updater = "Cargo"
        elif source.name in ("uv.lock", "requirements.lock"):
            updater = "uv"
        rows.add((path, kind, updater))
    return Table(("Source File", "Kind", "Updater"), sorted(rows), sources, code=("Source File",))
