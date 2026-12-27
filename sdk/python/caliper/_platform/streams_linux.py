"""Version 2 records identify a session inside a Linux network namespace."""
import logging
import os
import secrets
import threading

from .system_posix import private_folder

VERSION = 2
_stream_process = object()
import fcntl

# The fork handlers and each open and close use the same lock. A child
# must not keep an open description that can keep a dead stream listed.
_stream_fds: set[int] = set()
_stream_fds_lock = threading.Lock()

def _stream_after_fork() -> None:
    global _stream_process
    for fd in _stream_fds:
        os.close(fd)
    _stream_fds.clear()
    _stream_process = object()
    _stream_fds_lock.release()

os.register_at_fork(before=_stream_fds_lock.acquire,
                    after_in_parent=_stream_fds_lock.release,
                    after_in_child=_stream_after_fork)

def _open_stream_fd(path, flags, mode=0o777, *, dir_fd=None) -> int:
    with _stream_fds_lock:
        fd = os.open(path, flags | os.O_CLOEXEC | os.O_NOFOLLOW, mode, dir_fd=dir_fd)
        _stream_fds.add(fd)
        return fd

def _close_stream_fd(fd: int) -> None:
    with _stream_fds_lock:
        _stream_fds.remove(fd)
        os.close(fd)


def scope() -> tuple[str, int] | None:
    """Capture the boot and network namespace before the listener thread starts."""
    try:
        with open("/proc/sys/kernel/random/boot_id", encoding="ascii") as boot_file:
            boot = boot_file.read().strip()
        net_ns = os.stat("/proc/thread-self/ns/net").st_ino
    except (OSError, UnicodeError):
        return None
    return (boot, net_ns) if boot and net_ns else None


class Record:
    def _file_id(self):
        self._process = _stream_process
        self._fd = None
        return self.server.identity["id"]

    def _valid_scope(self):
        if self._scope is None:
            logging.getLogger("caliper").debug("cannot identify the Linux stream network namespace")
            return False
        return True

    def _in_owner(self) -> bool:
        # A child can inherit a held instance mutex. Check before taking it.
        return self._process is _stream_process and self._pid == os.getpid()

    @staticmethod
    def _matches_record(directory: int, name: str, fd: int) -> bool:
        try:
            named = os.stat(name, dir_fd=directory, follow_symlinks=False)
        except FileNotFoundError:
            return False
        return os.path.samestat(named, os.fstat(fd))

    def _publish(self, folder: str, body: bytes) -> bool:
        directory = _open_stream_fd(folder, os.O_RDONLY | os.O_DIRECTORY)
        try:
            why = private_folder(folder, fd=directory)
            if why:
                self._refuse(folder, why)
                return False
            name = os.path.basename(self.path)
            stem = os.path.splitext(name)[0]
            # Version 1 readers remove names that contain .json.tmp. by PID.
            tmp = f"{stem}.tmp.v2.{secrets.token_hex(8)}"
            fd = _open_stream_fd(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=directory)
            try:
                # Discovery tests only complete records. Take the lock before
                # writing any bytes, and hold both locks during replacement.
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                with os.fdopen(fd, "wb", closefd=False) as output:
                    output.write(body)
                previous = self._fd
                if previous is None:
                    # Link without replacement. A different producer can have
                    # the same PID and a colliding session ID.
                    try:
                        os.link(tmp, name, src_dir_fd=directory, dst_dir_fd=directory)
                    except FileExistsError:
                        name = f"{stem}-{secrets.token_hex(8)}.json"
                        os.link(tmp, name, src_dir_fd=directory, dst_dir_fd=directory)
                        self.path = os.path.join(folder, name)
                else:
                    if not self._matches_record(directory, name, previous):
                        return False
                    os.replace(tmp, name, src_dir_fd=directory, dst_dir_fd=directory)
                self._fd = fd
                if previous is not None:
                    _close_stream_fd(previous)
                return True
            finally:
                try:
                    os.unlink(tmp, dir_fd=directory)
                except OSError:
                    pass
                if self._fd != fd:
                    _close_stream_fd(fd)
        finally:
            _close_stream_fd(directory)

    def _unlink(self) -> None:
        fd = self._fd
        if fd is None:
            return
        try:
            folder, name = os.path.split(self.path)
            directory = _open_stream_fd(folder, os.O_RDONLY | os.O_DIRECTORY)
            try:
                if self._matches_record(directory, name, fd):
                    os.unlink(name, dir_fd=directory)
            finally:
                _close_stream_fd(directory)
        finally:
            _close_stream_fd(fd)
            self._fd = None
