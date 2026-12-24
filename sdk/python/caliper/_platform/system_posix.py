"""Process and file services on POSIX hosts."""
import os


def parent_pid():
    return os.getppid()


def app_folder(home, env, fallback):
    xdg = env.get("XDG_DATA_HOME")
    return os.path.join(xdg, "caliper") if xdg else os.path.join(home, ".local", "share", "caliper")


def private_folder(folder: str, *, fd: int | None = None) -> str:
    """Return why a POSIX folder is unsuitable for a private record."""
    import stat
    st = os.fstat(fd) if fd is not None else os.lstat(folder)
    if not stat.S_ISDIR(st.st_mode):
        return "is not a folder"
    if st.st_uid != os.getuid():
        return "is not owned by this user"
    if st.st_mode & 0o077:
        return "can be read or entered by other users (it needs mode 0700)"
    return ""
