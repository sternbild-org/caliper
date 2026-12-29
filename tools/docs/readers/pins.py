"""List dependency declarations and their updaters without copying versions."""

from __future__ import annotations

import configparser
import json
import tomllib
from collections import Counter
from fnmatch import fnmatchcase
from pathlib import Path

import yaml
from packaging.requirements import Requirement

from tools.boundaries.git_base import tree_files
from tools.docs.readers import Table


def updater(rules, kind, name):
    """Use the root update rules, including exclusions for individual packages."""
    if kind not in rules:
        return "Manual"
    for rule in rules[kind].get("ignore", []):
        if fnmatchcase(name, rule["dependency-name"]):
            return "Dependabot outside the excluded versions" if "versions" in rule else "Manual"
    return "Dependabot"


def job_pins(data, rules):
    """Read action references, images and literal tool selectors from YAML fields."""
    jobs = data.get("jobs", {"runs": data.get("runs", {})})
    for job, body in [("workflow", data), *jobs.items()]:
        for index, step in enumerate([body, *body.get("steps", [])]):
            site = f"{job} step {index}" if index else job
            action, _, ref = step.get("uses", "").partition("@")
            if ref:
                yield f"{site} {action}", updater(rules, "github-actions", action)
            for field in ("env", "with"):
                for key, value in step.get(field, {}).items():
                    selector = (key in ("CC", "CXX", "version", "toolchain")
                                or key.endswith(("_VERSION", "-version")))
                    if selector and "${{" not in str(value):
                        yield f"{site} {key}", "Manual"
        if "runs-on" in body and "${{" not in str(body["runs-on"]):
            yield f"{job} runs-on", "Manual"
        if "container" in body:
            yield f"{job} container", "Manual"
        matrix = body.get("strategy", {}).get("matrix", {})
        if isinstance(matrix, dict):
            for key, values in matrix.items():
                if key == "os" or key.endswith("-version"):
                    for index, _ in enumerate(values, 1):
                        yield f"{job} matrix {key} {index}", "Manual"
            for index, item in enumerate(matrix.get("include", []), 1):
                for key in item:
                    if key == "os" or key.endswith("-version"):
                        yield f"{job} matrix include {index} {key}", "Manual"


def python_pins(data, rules):
    project = data.get("project", {})
    if "requires-python" in project:
        yield "requires-python", "Manual"
    groups = {
        "build": data.get("build-system", {}).get("requires", []),
        "project": project.get("dependencies", []),
        **{f"extra {key}": value for key, value in project.get("optional-dependencies", {}).items()},
        **{f"group {key}": value for key, value in data.get("dependency-groups", {}).items()},
    }
    for group, entries in groups.items():
        for entry in entries:
            if isinstance(entry, str):
                req = Requirement(entry)
                if req.specifier or req.url:
                    tool = "Manual" if req.url else updater(rules, "uv", req.name)
                    yield f"{group} {req.name}", tool


def declarations(path, root, rules):
    source = root / path
    name = source.name
    if path == ".gitmodules":
        config = configparser.ConfigParser(interpolation=None)
        config.read(source, encoding="utf-8")
        for section in config.sections():
            module = config[section]["path"]
            yield module, updater(rules, "gitsubmodule", module)
    elif (path.startswith(".github/workflows/") and source.suffix in (".yml", ".yaml")
          or name in ("action.yml", "action.yaml")):
        yield from job_pins(yaml.load(source.read_text(encoding="utf-8"), Loader=yaml.BaseLoader), rules)
    elif name == "CMakePresets.json":
        # Only a literal compiler choice belongs to this file. CMake resolves inheritance.
        for preset in json.loads(source.read_text(encoding="utf-8")).get("configurePresets", []):
            for key, value in preset.get("environment", {}).items():
                if key in ("CC", "CXX") and isinstance(value, str) and "$" not in value:
                    yield f"{preset['name']} {key}", "Manual"
    elif name == "pyproject.toml":
        yield from python_pins(tomllib.loads(source.read_text(encoding="utf-8")), rules if path == name else {})
    elif name.startswith(("requirements", "constraints")) and source.suffix in (".txt", ".lock", ".in"):
        for line in source.read_text(encoding="utf-8").replace("\\\n", " ").splitlines():
            entry = line.split(" --hash", 1)[0].split(" #", 1)[0].strip()
            if entry and not entry.startswith(("#", "-")):
                req = Requirement(entry)
                if req.specifier or req.url:
                    yield req.name, "uv export" if name == "requirements.lock" else "Manual"
    elif name in ("Cargo.lock", "uv.lock"):
        for package in tomllib.loads(source.read_text(encoding="utf-8"))["package"]:
            if "source" not in package or "virtual" in package["source"]:
                yield package["name"], "Local project manifest"
            else:
                yield package["name"], "cargo update" if name == "Cargo.lock" else "uv lock --upgrade"
    elif name == "Cargo.toml":
        cargo = tomllib.loads(source.read_text(encoding="utf-8"))
        for section, body in [("", cargo), ("workspace ", cargo.get("workspace", {})),
                              *[(f"{key} ", value) for key, value in cargo.get("target", {}).items()]]:
            for group in ("dependencies", "dev-dependencies", "build-dependencies"):
                for crate in body.get(group, {}):
                    yield f"{section}{group} {crate}", "cargo add"
    elif name == "package.json":
        data = json.loads(source.read_text(encoding="utf-8"))
        for group in ("dependencies", "devDependencies", "optionalDependencies", "peerDependencies",
                      "overrides", "engines"):
            for package in data.get(group, {}):
                yield f"{group} {package}", "Manual" if group in ("overrides", "engines") else "npm install"
        if "packageManager" in data:
            yield "packageManager", "Manual"
    elif name == "package-lock.json":
        for key, item in json.loads(source.read_text(encoding="utf-8"))["packages"].items():
            if key and "version" in item:
                tool = "npm update" if "node_modules/" in key else "Local project manifest"
                yield key.removeprefix("node_modules/"), tool
    elif name.endswith("-version.txt") or name in (".python-version", ".node-version", "rust-toolchain.toml"):
        yield name.split("-version")[0].lstrip("."), "Manual"
    elif path in ("registry/demos.toml", "registry/examples.toml", "registry/versions.toml"):
        for key, entry in tomllib.loads(source.read_text(encoding="utf-8"))["entries"].items():
            if path == "registry/versions.toml" and key in ("arrow_ipc_library", "libtorch", "luau"):
                yield key, "Manual with the archive hash"
            for field in ("commit", "python_version"):
                if field in entry:
                    yield f"{key} {field}", "Manual"


def read(name: str, root: Path) -> Table:
    if name != "versions":
        raise ValueError(f"unknown pin table {name!r}")
    policy = ".github/dependabot.yml"
    rules = {item["package-ecosystem"]: item for item in yaml.safe_load((root / policy).read_text())["updates"]
             if item.get("directory") == "/"}
    rows = []
    sources = [policy]
    for path in tree_files(root):
        if (root / path).is_symlink():
            continue
        pins = Counter(declarations(path, root, rules))
        if pins:
            sources.append(path)
        for (pin, tool), count in sorted(pins.items()):
            for index in range(1, count + 1):
                rows.append((path, pin if count == 1 else f"{pin} ({index})", tool))
    return Table(("Source File", "Pin", "Updater"), rows, sources, code=("Source File", "Pin"))
