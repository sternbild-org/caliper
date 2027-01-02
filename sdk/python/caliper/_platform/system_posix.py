"""Process and file services on POSIX hosts."""
import os
import selectors
import signal
import socket
import sys
import threading
from contextlib import ExitStack, contextmanager


def _owns_signals(terminate):
    # None denotes a handler outside Python. Other signals, including
    # SIGCHLD from a loader worker, keep their actions during the drain.
    if signal.getsignal(signal.SIGTERM) is not terminate:
        return False
    action = signal.getsignal(signal.SIGINT)
    if all(action is not default for default in (signal.SIG_DFL, signal.SIG_IGN, signal.default_int_handler)):
        return False
    asyncio = sys.modules.get("asyncio")
    if asyncio is None:
        return True
    try:
        asyncio.get_running_loop()
    except RuntimeError:
        return True
    return False


def update_sigterm(active, terminate, *, install) -> None:
    # Only the main thread can install a Python signal handler.
    if threading.current_thread() is threading.main_thread():
        handler = signal.getsignal(signal.SIGTERM)
        running = active()
        if install and running and handler is signal.SIG_DFL:
            signal.signal(signal.SIGTERM, terminate)
        elif not running and handler is terminate:
            signal.signal(signal.SIGTERM, signal.SIG_DFL)


def _forward(reader, host):
    # Python writes one byte per signal. The descriptor of the script is nonblocking.
    while True:
        try:
            byte = reader.recv(1)
        except BlockingIOError:
            return
        if host != -1:
            try:
                os.write(host, byte)
            except OSError:
                # As in Python's signal handler, a full pipe must not block exit.
                pass


@contextmanager
def _wakeup_fd(reader, writer):
    sockets = reader.fileno(), writer.fileno()
    hosts = []
    try:
        # Keep the exchange and the store in C. A Python signal handler
        # can raise as soon as control returns to the interpreter.
        hosts.extend(map(signal.set_wakeup_fd, (sockets[1],)))
        # A socket can reuse a number that the script closed. Never forward
        # to our own socket or leave it registered after the drain.
        yield -1 if hosts[0] in sockets else hosts[0]
    finally:
        if hosts:
            # The exchange can raise before the yield. Read the saved
            # descriptor directly, before any other call can raise.
            host = -1 if hosts[0] in sockets else hosts[0]
            try:
                signal.set_wakeup_fd(host)
            except (OSError, ValueError):
                # Python keeps the current descriptor on failure. Detach
                # it before its number becomes available to another file.
                signal.set_wakeup_fd(-1)
                host = -1
            finally:
                _forward(reader, host)


class DrainEvent(threading.Event):
    """Wake the main thread on a signal or on completion of the network thread."""

    def __init__(self):
        super().__init__()
        self._lock = threading.Lock()
        self._writer = None
        self._signals = None

    def set(self):
        with self._lock:
            super().set()
            if self._writer is not None:
                self._writer.send(b"\0")

    def wait(self):
        if self._signals is None or threading.current_thread() is not threading.main_thread():
            return super().wait()
        reader, host, abort, stopped = self._signals
        done, writer = socket.socketpair()
        # Like multiprocessing.connection.wait, use poll to avoid the
        # descriptor limit of the fd_set that select uses.
        with done, writer, selectors.PollSelector() as poll:
            poll.register(reader, selectors.EVENT_READ)
            poll.register(done, selectors.EVENT_READ)
            try:
                # A host handler can raise directly after the store.
                with self._lock:
                    if self.is_set():
                        return
                    self._writer = writer
                while not self.is_set():
                    for key, _ in poll.select():
                        if key.fileobj is reader:
                            _forward(reader, host)
                            if stopped():
                                abort()
            finally:
                with self._lock:
                    self._writer = None

    @contextmanager
    def signals(self, server, terminate):
        if threading.current_thread() is not threading.main_thread() or not _owns_signals(terminate):
            yield
            return

        interrupted = False

        def record(signum, frame):
            nonlocal interrupted
            if signum == signal.SIGTERM:
                server._term_status = 128 + signum
            else:
                interrupted = True

        # Like Trio's WakeupSocketpair, keep a signal readable across the
        # interval between the interpreter lock release and the system wait.
        reader, writer = socket.socketpair()
        with reader, writer, ExitStack() as restore:
            reader.setblocking(False)
            writer.setblocking(False)
            restore.callback(signal.signal, signal.SIGTERM, terminate)
            signal.signal(signal.SIGTERM, record)
            if signal.getsignal(signal.SIGINT) is signal.default_int_handler:
                restore.callback(signal.signal, signal.SIGINT, signal.default_int_handler)
                signal.signal(signal.SIGINT, record)

            def stopped():
                return interrupted or server._term_status is not None

            with _wakeup_fd(reader, writer) as host:
                self._signals = reader, host, server._request_abort, stopped
                try:
                    if stopped():  # A signal before the exchange wrote to the earlier descriptor.
                        server._request_abort()
                    yield
                finally:
                    self._signals = None
        if interrupted and server._term_status is None:
            signal.default_int_handler(signal.SIGINT, None)


def socket_error_text(error: OSError) -> str:
    return os.strerror(error.errno) if error.errno else str(error)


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
