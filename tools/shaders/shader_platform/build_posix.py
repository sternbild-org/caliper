"""Cargo names the static library and executables according to the target ABI."""
import sys

system = "linux" if sys.platform.startswith("linux") else sys.platform
library = "libcaliper_wgsl.a"
exe = ""


def configure(env, path_entries, linker):
    # Cargo locates the system linker on the existing search path.
    pass
