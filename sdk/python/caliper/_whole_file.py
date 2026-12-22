"""One way to publish a file that a second process reads.

The helper writes the content to a new file in the folder of the target and
renames the new file over the target with ``os.replace``. POSIX defines that
rename as one atomic step, thus a reader opens the old file or the new file, and
never a part of either. Code Conventions, State Changes and Threads, states the
rule (Whole publication), and ``src/protocol/platform/whole_file.h`` is the same
helper in C++.

The module imports only the standard library, thus each module of Caliper Py
can import it, also a module that a run of the app imports before PyTorch.

On Windows, ``os.replace`` is ``MoveFileExW`` with ``MOVEFILE_REPLACE_EXISTING``.
A reader that holds the old file open without delete sharing makes that call
fail. Then the write raises the error, the old file stays whole, and the new
file is removed. The helper does not try again, because no wait can know when
that reader closes the file.
"""
from __future__ import annotations

import enum
import os
import secrets

try:
    import fcntl
except ImportError:          # Windows has no fcntl, and os.fsync calls FlushFileBuffers there
    fcntl = None


class Durability(enum.Enum):
    """How long the new content must last. The writer of each kind of file
    chooses one and states its reason at the call."""

    #: Visible whole to each other process, with no flush to the disk. For content
    #: that has no use after a crash of the machine, such as the address of a run.
    PROCESS = "process"
    #: On the disk when the call returns: the new file before the rename, and the
    #: folder entry after it. For data of a person, such as a checkpoint.
    DISK = "disk"


def write_whole_file(path, data: bytes, durability: Durability, *, owner_only: bool = False) -> None:
    """Write ``data`` to a new file beside ``path``, then rename it over ``path``.

    On an error, ``path`` is as it was, the new file is removed, and the error
    propagates. The folder must exist, because it belongs to the caller.
    ``owner_only`` creates the new file with mode 0600 on POSIX. The mode applies
    at creation, thus no other user can open private content before the rename.

    The new file has the name ``.<name>.<16 hexadecimal digits>.tmp``. A crash of
    the process before the rename leaves it in the folder, and the helper does not
    remove it later, because it cannot tell it from the new file of a writer that
    still runs.
    """
    folder, name = os.path.split(os.path.abspath(os.fspath(path)))
    # 64 random bits keep two writers of the same target apart. A name that exists
    # makes the exclusive creation fail, and the write raises that error.
    temp = os.path.join(folder, f".{name}.{secrets.token_hex(8)}.tmp")
    flags = (os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0)
             | getattr(os, "O_CLOEXEC", 0) | getattr(os, "O_BINARY", 0))
    fd = os.open(temp, flags, 0o600 if owner_only else 0o666)
    try:
        with os.fdopen(fd, "wb") as out:
            out.write(data)
            if durability is Durability.DISK:
                out.flush()
                _sync(out.fileno())
        os.replace(temp, path)
    except BaseException:
        try:
            os.unlink(temp)
        except OSError:
            pass
        raise
    if durability is Durability.DISK:
        _sync_folder(folder)


def _sync(fd: int) -> None:
    # As LevelDB SyncFd (util/env_posix.cc): on macOS, fsync gives the data to the
    # drive but does not make the drive write its cache, and F_FULLFSYNC does. A
    # file system with no F_FULLFSYNC, such as a network volume, gets fsync.
    full = getattr(fcntl, "F_FULLFSYNC", None)
    if full is not None:
        try:
            fcntl.fcntl(fd, full)
            return
        except OSError:
            pass
    os.fsync(fd)


def _sync_folder(folder: str) -> None:
    # The sync of the folder makes the new entry survive a crash. Windows opens no
    # folder through os.open, thus the rename has no sync of its own there.
    if not hasattr(os, "O_DIRECTORY"):
        return
    fd = os.open(folder, os.O_RDONLY | os.O_DIRECTORY)
    try:
        _sync(fd)
    finally:
        os.close(fd)
