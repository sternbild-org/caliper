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


class WholeFile:
    """Stage bytes beside the target. The caller owns the directory and any lock.

    The context removes an unpublished stage. A stream owner can supply its
    fork-aware descriptor functions and take the locked descriptor on success.
    """

    def __init__(self, path, durability: Durability, *, owner_only=False,
                 dir_fd=None, open_fd=os.open, close_fd=os.close):
        self.path = os.fspath(path)
        folder, name = os.path.split(self.path)
        if not name or (dir_fd is not None and folder):
            raise ValueError("Expected a file name in the destination folder.")
        self.folder = folder or "."
        self.dir_fd = dir_fd
        self.durability = durability
        self._close_fd = close_fd
        # An exclusive create rejects a collision. The 64 random bits give
        # two concurrent writers a collision probability of 1 in 2**64.
        self._temp = os.path.join(folder, f".{name}.{secrets.token_hex(8)}.tmp")
        flags = (os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0)
                 | getattr(os, "O_CLOEXEC", 0) | getattr(os, "O_BINARY", 0))
        self._fd = open_fd(self._temp, flags, 0o600 if owner_only else 0o666, dir_fd=dir_fd)
        try:
            self.stream = os.fdopen(self._fd, "wb", closefd=False)
        except BaseException:
            self._discard()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        try:
            self.stream.close()
        finally:
            self._discard()

    def _discard(self):
        try:
            if self._fd is not None:
                self._close_fd(self._fd)
        finally:
            if self._temp is not None:
                try:
                    os.unlink(self._temp, dir_fd=self.dir_fd)
                except FileNotFoundError:
                    pass

    def publish(self):
        """Replace the target, even if it is a link."""
        self._publish(self.path, False)

    def publish_new(self, name=None):
        """Refuse a name that exists. A stream can select another unused name."""
        if name is not None and (self.dir_fd is None or not name or os.path.dirname(name)):
            raise ValueError("Expected a file name in the open directory.")
        self._publish(name if name is not None else self.path, True)

    def _publish(self, target, exclusive):
        if not self.stream.closed:
            self.stream.close()
            if self.durability is Durability.DISK:
                _sync(self._fd)
            if self.dir_fd is None:
                # A Windows writer must close its own handle before a rename.
                fd, self._fd = self._fd, None
                self._close_fd(fd)
        if exclusive and os.name != "nt":
            # link fails if the target exists. Keep the temporary name for
            # the context to unlink without dropping the stream lock.
            os.link(self._temp, target, src_dir_fd=self.dir_fd, dst_dir_fd=self.dir_fd)
        else:
            rename = os.rename if exclusive else os.replace
            if self.dir_fd is None:
                rename(self._temp, target)
            else:
                rename(self._temp, target, src_dir_fd=self.dir_fd, dst_dir_fd=self.dir_fd)
            self._temp = None
        if self.durability is Durability.DISK:
            if self.dir_fd is not None:
                _sync(self.dir_fd)
            else:
                _sync_folder(self.folder)

    def take_fd(self) -> int:
        """Transfer the open file and its lock to the stream owner."""
        fd, self._fd = self._fd, None
        return fd


def write_whole_file(path, data: bytes, durability: Durability, *, owner_only: bool = False) -> None:
    """Publish bytes at once. A folder sync error can follow a successful rename."""
    with WholeFile(path, durability, owner_only=owner_only) as staged:
        staged.stream.write(data)
        staged.publish()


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


def publish_new_directory(stage, target) -> None:
    """Publish a complete folder without replacing even an empty folder."""
    # Windows rename refuses an existing entry. POSIX rename can remove an
    # empty directory, so request the exclusive variant of the native call.
    if os.name == "nt":
        os.rename(stage, target)
        return

    import ctypes

    libc = ctypes.CDLL(None, use_errno=True)
    source = os.fsencode(stage)
    destination = os.fsencode(target)
    if hasattr(libc, "renamex_np"):
        # Darwin stdio.h, RENAME_EXCL.
        result = libc.renamex_np(source, destination, 0x00000004)
    else:
        # Linux fcntl.h, AT_FDCWD and RENAME_NOREPLACE.
        result = libc.renameat2(-100, source, -100, destination, 1)
    if result:
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), target)
