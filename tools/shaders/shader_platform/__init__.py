"""Host toolchain for the shader generator and the WGSL library."""
import sys

if sys.platform == "win32":
    from . import build_win as host
elif sys.platform == "darwin":
    from . import build_mac as host
else:
    from . import build_posix as host
