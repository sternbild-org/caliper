"""Check OS and GPU branches in shared C, C++, Objective-C and CUDA sources."""

from collections import Counter, defaultdict
from pathlib import PurePosixPath
import re

from tools.boundaries import git_base
from tools.boundaries.native_source import SOURCE_SUFFIXES
from tools.registry.registry_devices import adapter_folders

FOLDERS = {"src", "sdk", "examples", "web", "tests", "tools", "cmake"}

# System Architecture, Extension Rules and Device Adapters. The registry
# and adapter interface live one level above the implementations and are
# shared. The recording backend implements no graphics interface.
PLATFORMS = (PurePosixPath("src/core/platform"), PurePosixPath("src/app/platform"))
ADAPTERS = tuple(PurePosixPath(folder) for folder in adapter_folders())
BACKENDS = {"metal_backend", "vulkan_backend", "webgpu_backend"}

# Match components of compiler and build macros, including vendor header
# probes such as __has_include(<cuda_runtime_api.h>). Compiler and CPU
# tests alone do not select an OS or GPU.
PLATFORM = re.compile(
    r"(?<![a-z0-9])(?:win(?:32|64|nt|dows)?|mingw(?:32|64)|cygwin|msys|"
    r"apple|mach|mac|macosx?|darwin|ios|iphone|tvos|watchos|target_os|"
    r"linux|android|unix|posix|freebsd|openbsd|netbsd|emscripten|"
    r"gpu|metal|mps|vulkan|vk|webgpu|wgpu|cuda(?:cc)?|nvidia|cudnn|"
    r"rocm|hip|hipcc|amd|opengl|opencl|directx|d3d\d*)(?![a-z0-9])", re.I
)
# Splice lines before comments, as in C translation phases 2 and 3. Keep
# quoted paths for header probes. Hide raw strings that can contain whole
# source files, and keep comments in string literals from hiding later code.
COMMENTS = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<delimiter>[^()\s\\]*)\(.*?\)(?P=delimiter)"'
    r'|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S
)
# C23 and C++23 also permit elifdef and elifndef.
CONDITION = re.compile(r"^[ \t]*#[ \t]*((?:if|elif)(?:n?def)?\b[^\n]*)", re.M)


def shared(name):
    path = PurePosixPath(name)
    if path.suffix not in SOURCE_SUFFIXES or path.parts[0] not in FOLDERS:
        return False
    if any(folder in path.parents for folder in PLATFORMS + ADAPTERS):
        return False
    return not (path.parent == PurePosixPath("src/compute/gfx") and path.stem in BACKENDS)


def conditions(source):
    def mask(match):
        text = match[0]
        if text.startswith(('"', "'")):
            return text
        return " " + "\n" * text.count("\n")

    code = COMMENTS.sub(mask, source.replace("\\\n", ""))
    for directive in CONDITION.findall(code):
        if PLATFORM.search(directive):
            yield " ".join(directive.split())


def count(texts):
    """Count each condition in each file. The condition is the detail, thus it does not name a path."""
    checked = False
    files = defaultdict(Counter)
    for path, text in texts:
        checked = True
        for condition in conditions(text):
            files[condition][path] += 1
    if not checked:
        raise ValueError("No shared sources for platform conditions")
    return files


def uses(root):
    """Yield the files that still hold conditions, for the work that removes them."""
    files = sum(count(git_base.tree_texts(root, shared)).values(), Counter())
    for path, total in sorted(files.items()):
        yield f"{path}: {total}"


def check(root, base):
    commit = git_base.resolve(root, base, "The platform condition check")
    now = count(git_base.tree_texts(root, shared))
    then = count(git_base.base_texts(root, commit, shared))
    files = sum(now.values(), Counter())
    print(f"platform: {files.total()} conditions in {len(files)} files, compared with {commit[:12]}")
    return [
        f"#{condition}: {current} uses, {base_count} at the base. More uses in: {', '.join(paths)}"
        for condition, current, base_count, paths in git_base.growth(now, then)
    ]
