"""Use the MSVC linker beside cl.exe if CMake did not name it."""
import os
import shutil

system = "windows"
library = "caliper_wgsl.lib"
exe = ".exe"


def configure(env, path_entries, linker):
    # Another program named link.exe can appear earlier on PATH.
    msvc_link = None
    if linker is not None:
        cand = os.path.abspath(str(linker))
        if os.path.isfile(cand):
            msvc_link = cand
    if msvc_link is None:
        cl_exe = shutil.which("cl", path=os.pathsep.join(path_entries))
        if cl_exe:
            cand = os.path.join(os.path.dirname(cl_exe), "link.exe")
            if os.path.isfile(cand):
                msvc_link = cand
    if msvc_link is not None:
        msvc_dir = os.path.dirname(msvc_link)
        path_entries[:] = [msvc_dir] + [p for p in path_entries if os.path.normcase(p) != os.path.normcase(msvc_dir)]
