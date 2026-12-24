"""The library and app need the same minimum deployment target."""
from .build_posix import exe, library

system = "macos"


def configure(env, path_entries, linker):
    # The package supports macOS 14 and later. Keep an explicit target from the caller.
    env.setdefault("MACOSX_DEPLOYMENT_TARGET", "14.0")
