"""Check OS and GPU branches in shared C, C++, Objective-C and CUDA sources."""

from pathlib import Path
import re

from tools.boundaries.check import sources
from tools.registry_devices import adapter_folders

FOLDERS = ("src", "sdk", "examples", "web", "tests", "tools", "cmake")

# System Architecture, Extension Rules and Device Adapters. The registry
# and adapter interface live one level above the implementations and are
# shared. The recording backend implements no graphics interface.
PLATFORMS = (Path("src/core/platform"), Path("src/app/platform"))
ADAPTERS = adapter_folders()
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


def shared(path):
    if any(folder in path.parents for folder in PLATFORMS + ADAPTERS):
        return False
    return not (path.parent == Path("src/compute/gfx") and path.stem in BACKENDS)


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


def scan(root):
    checked = False
    for path in sources(root, FOLDERS):
        if shared(path):
            checked = True
            for condition in conditions((root / path).read_text()):
                yield path.as_posix(), condition
    if not checked:
        raise ValueError("No shared sources for platform conditions")
