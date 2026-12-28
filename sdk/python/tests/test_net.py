"""caliper.serve(): the network route over wire protocol v3 (caliper/_net.py,
_net_ring.py, _net_dataview.py), tested with a websockets client and the codec
caliper/_wire.py. MPS cases skip without an MPS device."""
from __future__ import annotations

import asyncio
import collections
import errno
import gc
import json
import math
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import types
import weakref
from concurrent.futures import Future, ThreadPoolExecutor
from pathlib import Path

import numpy as np
import pytest
from _platform import posix_processes, records
import torch
import torch.nn.functional as F

import caliper
from conftest import DEVICES, requires_cuda
from caliper import _net, _wire as w
from net_helpers import RawViewer, close_viewer, confirm_attachment

PKG = Path(caliper.__file__).resolve().parent
websockets = pytest.importorskip("websockets")
from websockets.asyncio.client import connect  # noqa: E402
from websockets.exceptions import ConnectionClosed  # noqa: E402

MPS = torch.backends.mps.is_available()

try:
    from caliper import _netio  # noqa: F401  The sender tests use this import to select the native cases.
    NATIVE = True
except ImportError:
    NATIVE = False
# Every test with a server runs on both senders: the native one (caliper._netio,
# when it is built) and the pure-Python one.
MODES = ["python", pytest.param("native", marks=pytest.mark.skipif(
    not NATIVE, reason="caliper._netio is not built (python tools/package/build_netio.py)"))]


@pytest.fixture(params=MODES)
def mode(request, monkeypatch):
    monkeypatch.setenv("CALIPER_SESSION", "0")
    monkeypatch.setenv("CALIPER_NETIO", "1" if request.param == "native" else "0")
    return request.param


@pytest.fixture
def no_heartbeat(monkeypatch):
    """No PING falls due. Name this fixture before `server` in a test whose peer stops its
    reader: that peer answers no PING, and the heartbeat could end the link before the event under test."""
    monkeypatch.setattr(w, "PING_INTERVAL_MS", 2**31 - 1)   # the largest interval that both senders take


@pytest.fixture
def server(mode):
    s = caliper.serve(port=0)
    assert (type(s).__name__ == "NativeServer") == (mode == "native")
    yield s
    s.close()


def run(coro):
    return asyncio.run(coro)


async def _pump_until(event, pump):
    """Drive training on this thread while the event loop receives the result."""
    result = asyncio.ensure_future(event)
    loop = asyncio.get_running_loop()
    failed = loop.create_future()

    def step():
        if result.done() or failed.done():
            return
        try:
            pump()
        except BaseException as exc:
            failed.set_result(exc)
        else:
            loop.call_soon(step)

    loop.call_soon(step)
    try:
        done, _ = await asyncio.wait((result, failed), return_when=asyncio.FIRST_COMPLETED)
        if failed in done:
            raise failed.result()
        return result.result()
    finally:
        failed.cancel()
        if not result.done():
            result.cancel()
        await asyncio.gather(result, return_exceptions=True)


class Client:
    """A viewer: HELLO, then everything decoded; helpers to wait for a type. The connection
    ends at the VIEWS that confirms the attachment (net_helpers.confirm_attachment)."""

    def __init__(self, server, origin=None, url=None, max_queue=16, *, answer_ping=True):
        self.url = url or server.stream_url
        self.origin = origin
        self.max_queue = max_queue
        self.answer_ping = answer_ping
        self.ws = None
        self.inbox: list = []
        self.views: set = set()               # names in the last VIEWS received

    async def __aenter__(self):
        kw = {"origin": self.origin} if self.origin else {}
        self.ws = await connect(self.url, max_size=None, compression=None, ping_interval=None,
                                open_timeout=None, close_timeout=None, max_queue=self.max_queue,
                                **kw)
        await self.send(w.Hello("viewer", software={"name": "test", "version": "0"}))
        self.welcome = await self.expect(w.Welcome)
        await confirm_attachment(self)
        return self

    async def __aexit__(self, *exc):
        await self.close()

    async def close(self):
        await close_viewer(self.ws)

    async def send(self, msg):
        await self.ws.send(w.encode(msg))

    async def recv_frame(self):
        frame = await self.ws.recv()
        m = w.decode(frame)
        if isinstance(m, w.Views):
            self.views = {v["name"] for v in m.views}
        if type(m) is w.Ping and self.answer_ping:
            await self.send(w.Pong(m.nonce))
        return m, len(frame)

    async def recv(self):
        m, _ = await self.recv_frame()
        return m

    async def expect(self, cls, pred=lambda m: True, pump=None):
        """Return the first matching message and keep earlier messages in order."""
        for i, m in enumerate(self.inbox):
            if isinstance(m, cls) and pred(m):
                return self.inbox.pop(i)

        async def receive():
            while True:
                m = await self.recv()
                if isinstance(m, cls) and pred(m):
                    return m
                self.inbox.append(m)

        if pump is None:
            return await receive()
        return await _pump_until(receive(), pump)

    async def subscribe(self, sub, view, data_view=None, max_rate=None, pump=None):
        if view not in self.views:
            await self.expect(w.Views, pred=lambda m: any(v["name"] == view for v in m.views),
                              pump=pump)
        await self.send(w.Subscribe(sub, view, 100 + sub, max_rate, data_view))
        return await self.expect(w.ViewReply, pred=lambda m: m.request_id == 100 + sub, pump=pump)


def _due(ring):
    """The next call of each view takes a snapshot, however short the time since the last one is."""
    ring.next_due = ring.tick_next = 0.0
    for v in ring.views.values():
        for g in v.groups.values():
            g.last = -math.inf


@pytest.mark.gpu
@requires_cuda
def test_a_graph_capture_stays_whole_while_the_pump_asks_for_a_copy(server, cuda_capture, held_question):
    weights = torch.arange(6.0, device="cuda").reshape(2, 3)

    async def go():
        async with Client(server) as c:
            caliper.show(weights, "weights", rate=0)
            assert (await c.subscribe(1, "weights")).error is None
            during = held_question("caliper.net")
            _due(server.ring)
            assert caliper.show(weights, "weights", rate=0)
            cuda_capture(during)
            assert ((await c.expect(w.Snapshot)).data.array() == weights.cpu().numpy()).all()
    run(go())


def _http(port, path, headers, method="GET"):
    """A raw HTTP/1.1 request; returns (status, headers dict, body)."""
    with socket.create_connection(("127.0.0.1", port), timeout=None) as s:
        lines = [f"{method} {path} HTTP/1.1"] + [f"{k}: {v}" for k, v in headers.items()]
        s.sendall(("\r\n".join(lines) + "\r\n\r\n").encode())
        data = b""
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
            if b"\r\n\r\n" in data:
                head, _, body = data.partition(b"\r\n\r\n")
                hdrs = {}
                for line in head.decode().split("\r\n")[1:]:
                    k, _, v = line.partition(":")
                    hdrs[k.strip().lower()] = v.strip()
                n = int(hdrs.get("content-length", "-1"))
                if n < 0 or len(body) >= n:
                    break
    status = int(head.split()[1])
    return status, hdrs, body


UPGRADE = {"Upgrade": "websocket", "Connection": "Upgrade", "Sec-WebSocket-Version": "13",
           "Sec-WebSocket-Key": "dGhlIHNhbXBsZSBub25jZQ=="}


# ---------------------------------------------------------------------------
# import and hot-path hygiene
# ---------------------------------------------------------------------------
def test_import_caliper_loads_neither_torch_nor_websockets():
    code = ("import sys, caliper; "
            "bad = [m for m in ('torch', 'websockets', 'caliper._net') if m in sys.modules]; "
            "sys.exit(repr(bad) if bad else 0)")
    r = subprocess.run([sys.executable, "-c", code], env={**os.environ, "PYTHONPATH": str(PKG.parent)},
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


def test_no_viewer_means_no_work(server):
    assert not server.transport.attached()
    t = torch.randn(64, 64)
    assert caliper.show(t, name="idle") is False
    caliper.series(1.0, name="idle_s")                  # retained, not sent
    assert "idle" not in server.stats()["views"]         # never reached the ring


def test_serve_twice_and_close(server):
    assert caliper.serve() is server
    assert caliper._server is server and _net.current_server() is server
    assert server.url == f"http://127.0.0.1:{server.port}/?token={server.token}"
    assert server.stream_url == f"ws://127.0.0.1:{server.port}/v3/stream?token={server.token}"
    assert len(server.token) >= w.TOKEN_MIN
    server.close()
    assert server.closed and caliper._server is None and _net.current_server() is None
    assert caliper._series_tap is None
    s2 = caliper.serve()
    assert s2 is not server and s2.port != 0
    s2.close()


def test_context_manager(mode):
    with caliper.serve() as s:
        assert not s.closed
    assert s.closed and caliper._server is None


def test_serve_writes_its_stream_file_for_the_app(mode, tmp_path, monkeypatch):
    """serve() publishes a private discovery record and updates its views."""
    data = tmp_path / "data"
    monkeypatch.setenv("CALIPER_DATA_DIR", str(data))
    assert _net.app_data_dir() == str(data)
    s = caliper.serve()
    try:
        name = records.stream_name(s)
        path = data / "streams" / f"{name}.json"
        assert list((data / "streams").glob("*.json")) == [path]
        assert path.stat().st_mode & 0o777 == 0o600
        assert (data / "streams").stat().st_mode & 0o777 == 0o700
        info = json.loads(path.read_text())
        assert info["version"] == records.version
        assert info["pid"] == os.getpid()
        assert info["host"] == socket.gethostname()
        assert info["session"] == s.session
        assert info["script"] == s.identity["script"]
        assert info["start_unix_ms"] == s.identity["start_unix_ms"]
        assert info["port"] == s.port
        # Only this private file gives the right to control. No public name of the server holds its token.
        assert info["stream_url"] == f"ws://127.0.0.1:{s.port}/v3/stream?token={s._control_token}"
        assert s._control_token != s.token
        assert s._control_token not in f"{s.url} {s.stream_url} {s!r} {s.stats()}"
        assert info["control"] is True
        fields = {"version", "pid", "host", "session", "script", "start_unix_ms", "port",
                  "stream_url", "control", "views"}
        fields.update(records.identity(info))
        assert set(info) == fields
        # A new view reaches the file from the pump thread (a series registers
        # its view at once; a heatmap only once a viewer is attached).
        published = threading.Event()
        write = s._stream_file.write

        def record_write(views=None):
            ok = write(views)
            if views is not None and "loss_s" in views:
                published.set()
            return ok

        monkeypatch.setattr(s._stream_file, "write", record_write)
        caliper.series(1.0, name="loss_s")
        published.wait()
        assert "loss_s" in json.loads(path.read_text())["views"]
        assert not list((data / "streams").glob("*.tmp.*"))
    finally:
        s.close()
    assert not path.exists()
    s = caliper.serve(control=False)
    try:
        name = records.stream_name(s)
        path = data / "streams" / f"{name}.json"
        assert list((data / "streams").glob("*.json")) == [path]
        assert json.loads(path.read_text())["control"] is False
    finally:
        s.close()
    assert not path.exists()


def test_stream_file_is_never_written_through_a_shared_folder(mode, tmp_path, monkeypatch, capfd):
    """A streams/ folder that others may enter (a shared or pre-made data
    folder) gets no stream file: a link planted at the temporary name must
    not receive the token. The script says why, without the token."""
    data = tmp_path / "data"
    streams = data / "streams"
    streams.mkdir(parents=True)
    os.chmod(streams, 0o777)
    target = tmp_path / "planted-target"
    target.write_text("untouched\n")
    os.symlink(target, streams / f"{os.getpid()}.json.tmp.{os.getpid()}")
    monkeypatch.setenv("CALIPER_DATA_DIR", str(data))
    s = caliper.serve()
    try:
        assert target.read_text() == "untouched\n"
        assert not list(streams.glob("*.json"))
        err = capfd.readouterr().err
        assert "the stream file is not written" in err and "0700" in err
        assert s.token not in err
    finally:
        s.close()


@pytest.mark.skipif(records.version != 1, reason="the fixed temporary name applies to stream record version 1 on macOS and Windows")
def test_stream_file_replaces_a_leftover_without_following_it(mode, tmp_path, monkeypatch):
    """In a folder of this user's alone, a leftover at the temporary name is
    removed and the file is made new, never written through."""
    data = tmp_path / "data"
    streams = data / "streams"
    streams.mkdir(parents=True, mode=0o700)
    os.chmod(streams, 0o700)
    target = tmp_path / "leftover-target"
    target.write_text("untouched\n")
    os.symlink(target, streams / f"{os.getpid()}.json.tmp.{os.getpid()}")
    monkeypatch.setenv("CALIPER_DATA_DIR", str(data))
    s = caliper.serve()
    try:
        path = streams / f"{os.getpid()}.json"
        assert path.is_file() and not path.is_symlink()
        assert path.stat().st_mode & 0o777 == 0o600
        assert json.loads(path.read_text())["stream_url"] == s._control_stream_url
        assert target.read_text() == "untouched\n"
    finally:
        s.close()


@pytest.fixture
def linux_stream_record(tmp_path, monkeypatch):
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path))
    server = types.SimpleNamespace(identity={"id": "clp-fixture", "script": "train.py", "start_unix_ms": 1},
                                   port=54321, stream_url="ws://127.0.0.1:54321/v3/stream?token=watch",
                                   _control_stream_url="ws://127.0.0.1:54321/v3/stream?token=fixture",
                                   control=False)
    record = _net.StreamFile(server, _net._stream_scope())
    assert record.write(())
    try:
        yield record
    finally:
        record.remove()


@pytest.mark.skipif(records.version != 2, reason="Linux owner locks")
def test_stream_file_locks_both_inodes_before_replacement(linux_stream_record, monkeypatch):
    import fcntl

    record = linux_stream_record
    path = Path(record.path)
    replace = os.replace
    checked = []

    def check_replace(src, dst, *, src_dir_fd=None, dst_dir_fd=None):
        if dst == path.name:
            # The version 1 reader skips this name before it tests a PID.
            assert src.startswith(f"{path.stem}.tmp.v2.")
            assert ".json.tmp." not in src and not src.endswith(".json")
            for name, directory in ((src, src_dir_fd), (dst, dst_dir_fd)):
                with os.fdopen(os.open(name, os.O_RDWR, dir_fd=directory), "rb") as current:
                    with pytest.raises(BlockingIOError):
                        fcntl.flock(current, fcntl.LOCK_EX | fcntl.LOCK_NB)
            checked.append(dst)
        return replace(src, dst, src_dir_fd=src_dir_fd, dst_dir_fd=dst_dir_fd)

    monkeypatch.setattr(os, "replace", check_replace)
    assert record.write(("second",))
    assert checked == [path.name]
    assert json.loads(path.read_text())["views"] == ["second"]


@pytest.mark.skipif(records.version != 2, reason="Linux record names and ownership")
def test_stream_file_collision_and_unowned_replacement(linux_stream_record, tmp_path):
    record = linux_stream_record
    original = Path(record.path)
    other = _net.StreamFile(record.server, _net._stream_scope())
    try:
        assert other.path == record.path
        assert other.write(("other",))
        assert other.path != record.path
        assert json.loads(original.read_text())["views"] == []
        assert json.loads(Path(other.path).read_text())["views"] == ["other"]
    finally:
        other.remove()
    assert not Path(other.path).exists()
    assert original.exists()

    replacement = tmp_path / "replacement"
    replacement.write_text("other owner's file")
    replacement.replace(original)
    assert not record.write(("update",))
    record.remove()
    assert original.read_text() == "other owner's file"


@pytest.mark.skipif(records.version != 2, reason="Linux owner locks and fork")
def test_stream_file_fork_child_releases_the_descriptor(linux_stream_record):
    import errno
    import fcntl

    record = linux_stream_record
    path = Path(record.path)
    with record._lock:
        fd = record._fd
        assert fd is not None
        pid = os.fork()
        if pid == 0:
            code = 1
            try:
                record.remove()
                if not record.write(("fork child",)):
                    try:
                        os.fstat(fd)
                    except OSError as e:
                        code = int(e.errno != errno.EBADF)
            finally:
                os._exit(code)
    _, status = os.waitpid(pid, 0)
    assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0
    with path.open("r+b") as current:
        with pytest.raises(BlockingIOError):
            fcntl.flock(current, fcntl.LOCK_EX | fcntl.LOCK_NB)
    assert json.loads(path.read_text())["views"] == []
    record.remove()
    assert not path.exists()


@pytest.mark.skipif(records.version != 2, reason="Linux network namespace identity")
def test_stream_file_without_network_identity_leaves_serve_working(mode, tmp_path, monkeypatch):
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path))
    monkeypatch.setattr(_net, "_stream_scope", lambda: None)
    with caliper.serve() as server:
        assert not server.closed and server.url.startswith("http://127.0.0.1:")
        assert not list((tmp_path / "streams").glob("*.json"))


def test_stream_file_failure_leaves_serve_working(mode, tmp_path, monkeypatch):
    blocked = tmp_path / "file"
    blocked.write_text("not a folder")
    monkeypatch.setenv("CALIPER_DATA_DIR", str(blocked))      # streams/ cannot be made under a file
    s = caliper.serve()
    try:
        assert not s.closed and s.url.startswith("http://127.0.0.1:")
    finally:
        s.close()


# ---------------------------------------------------------------------------
# the upgrade and the handshake
# ---------------------------------------------------------------------------
def _upgrade(server, path=None, host=None, origin=None):
    h = dict(UPGRADE, Host=host or f"127.0.0.1:{server.port}")
    if origin is not None:
        h["Origin"] = origin
    return _http(server.port, path or f"/v3/stream?token={server.token}", h)[0]


def test_upgrade_accepted_from_loopback_origins(server):
    assert _upgrade(server) == 101
    assert _upgrade(server, host=f"localhost:{server.port}") == 101
    assert _upgrade(server, host=f"LOCALHOST:{server.port}") == 101
    for origin in ("null", f"http://127.0.0.1:{server.port}", "http://127.0.0.1:8888",
                   "http://localhost:8888", "https://localhost", "http://[::1]:8888",
                   "vscode-webview://1abc2def"):
        assert _upgrade(server, origin=origin) == 101, origin


def test_jupyterlab_origin(server):
    """A WebSocket from a JupyterLab page carries its page's origin."""
    async def go():
        async with Client(server, origin="http://127.0.0.1:8888") as c:
            assert c.welcome.role == "producer"
    run(go())


@pytest.mark.parametrize("path", ["/v3/stream", "/v3/stream?token=", "/v3/stream?token=wrong",
                                  "/v3/stream?tok=x"])
def test_bad_token_403(server, path):
    assert _upgrade(server, path=path) == 403


def test_token_compared_whole(server):
    assert _upgrade(server, path=f"/v3/stream?token={server.token[:-1]}") == 403
    assert _upgrade(server, path=f"/v3/stream?token={server.token}x") == 403


@pytest.mark.parametrize("host", ["evil.example", "127.0.0.1", "127.0.0.1:1", "localhost",
                                  "attacker.test:{port}", "0.0.0.0:{port}"])
def test_bad_host_403(server, host):
    assert _upgrade(server, host=host.format(port=server.port)) == 403


@pytest.mark.parametrize("origin", ["https://evil.example", "http://127.0.0.1.evil.example",
                                    "http://localhost:8888/path", "http://user@localhost",
                                    "file://", "vscode-webview://", ""])
def test_bad_origin_403(server, origin):
    assert _upgrade(server, origin=origin) == 403


def test_other_paths_404(server):
    h = {"Host": f"127.0.0.1:{server.port}"}
    assert _http(server.port, "/v3/other", h)[0] == 404
    assert _http(server.port, "/../etc/passwd", h)[0] == 404


@pytest.mark.parametrize("method", ["POST", "HEAD", "PUT", "OPTIONS"])
def test_only_get(server, method):
    h = {"Host": f"127.0.0.1:{server.port}", "Content-Length": "0"}
    st, hdrs, _ = _http(server.port, "/", h, method)
    assert st == 405 and hdrs["allow"] == "GET"


def test_producer_refused_4002(server):
    async def go():
        async with connect(server.stream_url, max_size=None, open_timeout=None,
                           close_timeout=None, ping_interval=None) as ws:
            await ws.send(w.encode(w.Hello("producer", session={
                "id": "clp-1-abc", "script": "x", "pid": 1, "start_unix_ms": 1})))
            m = w.decode(await ws.recv())
            assert isinstance(m, w.Error) and m.fatal
            with pytest.raises(ConnectionClosed):
                await ws.recv()
            return ws.close_code
    assert run(go()) == w.CLOSE_ROLE_REFUSED


def test_wrong_major_4001(server):
    async def go():
        async with connect(server.stream_url, max_size=None, open_timeout=None,
                           close_timeout=None, ping_interval=None) as ws:
            b = bytearray(w.encode(w.Hello("viewer")))
            b[4] = 4
            await ws.send(bytes(b))
            with pytest.raises(ConnectionClosed):
                await ws.recv()
            return ws.close_code
    assert run(go()) == w.CLOSE_UNSUPPORTED_MAJOR


def test_text_message_1003(server):
    async def go():
        async with Client(server) as c:
            await c.ws.send("hello")
            with pytest.raises(ConnectionClosed):
                while True:
                    await c.ws.recv()
            return c.ws.close_code
    assert run(go()) == w.CLOSE_UNSUPPORTED_DATA


def test_first_message_must_be_hello(server):
    async def go():
        async with connect(server.stream_url, max_size=None, open_timeout=None,
                           close_timeout=None, ping_interval=None) as ws:
            await ws.send(w.encode(w.Ping(1)))
            with pytest.raises(ConnectionClosed):
                while True:
                    await ws.recv()
            return ws.close_code
    assert run(go()) == w.CLOSE_PROTOCOL_ERROR


def test_handshake_timeout_4003(mode, monkeypatch):
    monkeypatch.setattr(w, "HANDSHAKE_TIMEOUT_MS", 300)
    server = caliper.serve()

    async def go():
        async with connect(server.stream_url, max_size=None, open_timeout=None,
                           close_timeout=None, ping_interval=None) as ws:
            with pytest.raises(ConnectionClosed):
                await ws.recv()
            return ws.close_code, ws.close_reason
    try:
        assert run(go()) == (w.CLOSE_HANDSHAKE_TIMEOUT, "The peer did not complete the handshake.")
    finally:
        server.close()


@pytest.mark.parametrize("wrong_nonce", [False, True], ids=["no-reply", "wrong-nonce"])
def test_only_matching_pong_keeps_the_connection(mode, monkeypatch, wrong_nonce):
    monkeypatch.setattr(w, "PING_INTERVAL_MS", 1000)
    monkeypatch.setattr(w, "PONG_TIMEOUT_MS", 3000)
    server = caliper.serve()

    async def go():
        async with Client(server, answer_ping=False) as c:
            first = await c.expect(w.Ping)
            await c.send(w.Pong(first.nonce))
            second = await c.expect(w.Ping)
            assert second.nonce != first.nonce
            if wrong_nonce:
                await c.send(w.Pong(first.nonce))
            with pytest.raises(ConnectionClosed):
                await c.expect(w.Ping)
            return c.ws.close_code, c.ws.close_reason
    try:
        assert run(go()) == (w.CLOSE_IDLE_TIMEOUT, "The peer did not answer the ping.")
    finally:
        server.close()


def test_handshake_sessions_views_ping(server):
    async def go():
        async with Client(server) as c:
            assert c.welcome.session["id"] == server.session
            assert w.CAP_EVENTS in c.welcome.capabilities
            ss = await c.expect(w.Sessions)
            assert [s["id"] for s in ss.sessions] == [server.session]
            assert ss.sessions[0]["state"] == "live"
            v = await c.expect(w.Views)
            assert v.session == server.session
            await c.send(w.Ping(77))
            assert (await c.expect(w.Pong)).nonce == 77
            await c.send(w.Attach("clp-0-nope"))
            err = await c.expect(w.Error)
            assert err.code == w.ERR_UNKNOWN_SESSION
            await c.send(w.Attach(None))
            # The VIEWS of the detachment, and not a list that the server sent before it.
            v = await c.expect(w.Views, pred=lambda m: m.session is None)
            assert v.views == []
            assert not server.transport.attached()
    run(go())


# ---------------------------------------------------------------------------
# static files
# ---------------------------------------------------------------------------
def test_viewer_page_without_assets(mode, monkeypatch, tmp_path):
    monkeypatch.setenv("CALIPER_WEB_DIR", str(tmp_path))            # an empty folder
    with caliper.serve() as server:
        st, h, body = _http(server.port, "/", {"Host": f"127.0.0.1:{server.port}"})
        assert st == 200 and h["content-type"].startswith("text/html")
        assert b"not built" in body and h["cache-control"] == "no-store"
        assert _http(server.port, "/caliper-view.js", {"Host": f"127.0.0.1:{server.port}"})[0] == 404


def test_static_files_from_assets(mode, monkeypatch, tmp_path):
    files = {"index.html": b"<!doctype html><p>page", "caliper-view.js": b"export {}",
             "views.wasm": b"\0asm\1\0\0\0", "fonts/a.woff2": b"wOF2"}
    for name, body in files.items():
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / name).write_bytes(body)
    (tmp_path / ".hidden").write_bytes(b"secret")
    monkeypatch.setenv("CALIPER_WEB_DIR", str(tmp_path))
    types_ = {"html": "text/html; charset=utf-8", "js": "text/javascript; charset=utf-8",
              "wasm": "application/wasm", "woff2": "font/woff2"}
    with caliper.serve() as server:
        host = {"Host": f"127.0.0.1:{server.port}"}
        for path, name in [("/", "index.html"), ("/?token=x", "index.html"),
                           ("/caliper-view.js", "caliper-view.js"), ("/views.wasm", "views.wasm"),
                           ("/fonts/a.woff2", "fonts/a.woff2")]:
            st, h, body = _http(server.port, path, host)
            assert st == 200 and body == files[name], path
            assert h["content-type"] == types_[name.rsplit(".", 1)[1]]
            assert h["cache-control"] == "no-store"
            assert "access-control-allow-origin" not in h
        st, h, _ = _http(server.port, "/views.wasm", dict(host, Origin="http://127.0.0.1:8888"))
        assert st == 200 and h["access-control-allow-origin"] == "http://127.0.0.1:8888"
        assert h["vary"] == "Origin"
        st, h, _ = _http(server.port, "/views.wasm", dict(host, Origin="https://evil.example"))
        assert st == 200 and "access-control-allow-origin" not in h
        assert _http(server.port, "/missing.js", host)[0] == 404
        assert _http(server.port, "/.hidden", host)[0] == 404
        assert _http(server.port, "/../x", host)[0] == 404
        assert _http(server.port, "/", {"Host": "evil.example"})[0] == 403


# ---------------------------------------------------------------------------
# the message flow of each kind
# ---------------------------------------------------------------------------
@pytest.mark.parametrize("device", DEVICES)
def test_heatmap_pooled_to_budget(server, device):
    W = torch.randn(700, 1000, device=device)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "w", pump=show)
            assert r.data_view == {"source": "data", "index": {}, "reduce": {},
                                   "budget": {"max_extent": 512, "pool": "mean"}}
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert s.kind == w.Kind.HEATMAP and a.shape == (512, 512) and a.dtype == np.float32
            ref = F.adaptive_avg_pool2d(W.cpu()[None, None], (512, 512))[0, 0].numpy()
            assert np.allclose(a, ref, atol=1e-5)
            assert s.axes == [{"dim": "row", "start": 0, "step": 1, "count": 700, "size": 512},
                              {"dim": "col", "start": 0, "step": 1, "count": 1000, "size": 512}]
            lo, hi = s.stats                     # the whole tensor's range (docs/python/caliper-lib-api.md)
            full = [pytest.approx(W.min().cpu().item()), pytest.approx(W.max().cpu().item())]
            assert [lo, hi] == full
            assert s.flags == w.SNAP_AUTO_VMIN | w.SNAP_AUTO_VMAX and s.data_view == r.data_view
            # a new budget through VIEW_REQUEST
            await c.send(w.ViewRequest(9, 1, "w", {"budget": {"max_extent": 100, "pool": "max"}}))
            rr = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 9, pump=show)
            assert rr.data_view["budget"] == {"max_extent": 100, "pool": "max"}
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.data.shape == (100, 100))
            ref = F.adaptive_max_pool2d(W.cpu()[None, None], (100, 100))[0, 0].numpy()
            assert np.array_equal(s.data.array(), ref)
            assert s.stats == full
            # a zoom keeps the colour range of the whole tensor, as the engine's slow path does
            await c.send(w.ViewRequest(10, 1, "w", {"index": {"row": [100, 200], "col": [0, 400, 4]}}))
            rr = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 10, pump=show)
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.data_view == rr.data_view)
            assert np.array_equal(s.data.array(), W.cpu().numpy()[100:200, 0:400:4])
            assert s.stats == full
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_mosaic_range_leaves_out_the_padding(server, device):
    x = torch.rand(10, 6, 5, device=device) + 2.0          # 10 channels: a 4x3 mosaic, 2 cells NaN
    show = lambda: caliper.show(x, name="mosaic", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "mosaic", pump=show)
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert np.isnan(a).any() and a.shape == (18, 20)
            assert s.stats == pytest.approx([float(np.nanmin(a)), float(np.nanmax(a))])
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_image(server, device):
    img = torch.rand(3, 600, 300, device=device)
    show = lambda: caliper.show(img, name="img", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "img", pump=show)
            assert r.data_view["budget"] == {"max_extent": 512}
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert s.kind == w.Kind.IMAGE and a.shape == (512, 300, 4) and a.dtype == np.uint8
            assert (a[..., 3] == 255).all()
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_points_sampled_with_their_labels(server, device):
    n = 250_000
    z = torch.randn(n, 3, device=device)
    labels = (torch.arange(n, device=device) % 7).float()
    pts = lambda: caliper.points(z, labels, name="emb", classes=7, rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "emb", pump=pts)
            assert r.data_view["budget"] == {"max_points": 100_000}
            s = await c.expect(w.Snapshot, pump=pts)
            d, aux = s.data.array(), s.aux.array()
            assert d.shape == (100_000, 3) and aux.shape == (100_000,)
            rows = np.arange(100_000, dtype=np.int64) * n // 100_000
            assert np.array_equal(d, z.cpu().numpy()[rows])
            assert np.array_equal(aux, (rows % 7).astype(np.float32))      # same rows
            assert s.points_dims == 3 and s.label_count == 7
            assert s.stats[2] == pytest.approx(d[:, 0].min()) and s.stats[7] == pytest.approx(d[:, 2].max())
            # the stride sample is stable while N does not change
            s2 = await c.expect(w.Snapshot, pump=pts, pred=lambda m: m.seq > s.seq)
            assert np.array_equal(s2.data.array(), d)
            await c.send(w.ViewRequest(5, 1, "emb", {"budget": {"max_points": 1000}}))
            await c.expect(w.ViewReply, pred=lambda m: m.request_id == 5, pump=pts)
            s3 = await c.expect(w.Snapshot, pump=pts, pred=lambda m: m.data.shape[0] == 1000)
            assert s3.axes == [{"dim": "point", "start": 0, "step": 1, "count": n, "size": 1000}]
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_points_2d_compact(server, device):
    z = torch.randn(500, 2, device=device)
    pts = lambda: caliper.points(z, name="p2", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "p2", pump=pts)
            s = await c.expect(w.Snapshot, pump=pts)
            assert s.data.array().shape == (500, 2) and s.aux is None and s.points_dims == 2
            assert np.array_equal(s.data.array(), z.cpu().numpy())
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_histogram(server, device):
    x = torch.randn(10_000, device=device)
    hist = lambda: caliper.histogram(x, name="h", bins=32, rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "h", pump=hist)
            s = await c.expect(w.Snapshot, pump=hist)
            a = s.data.array()
            assert s.kind == w.Kind.HISTOGRAM and a.shape == (32,) and a.sum() == 10_000
            assert s.stats[0] == pytest.approx(x.min().cpu().item())
            assert s.axes == []
    run(go())


def test_a_subscription_during_the_first_call_of_a_series_gets_its_values(server, monkeypatch):
    """The sender announces a new series while the script is still in its first call. A viewer that
    subscribes at once gets each value, as a viewer that comes later does."""
    ring = server.producer.ring
    wake = ring._wake
    subscribed = threading.Event()

    def attach(viewer):
        viewer.send(w.Hello("viewer", [], {"name": "test", "version": "0"}))
        return viewer.expect(lambda m: isinstance(m, w.Views) and m.session, "the attachment")

    def subscribe(viewer, sub, name):
        viewer.send(w.Subscribe(sub, name, sub))
        reply = viewer.expect(lambda m: isinstance(m, w.ViewReply) and m.sub == sub, "the reply")
        assert reply.error is None

    def values(viewer, name, last):
        """The values of each series of this viewer, up to the value `last` of the series `name`."""
        got = collections.defaultdict(list)
        while last not in got[name]:
            m = viewer.expect(lambda m: isinstance(m, w.Series), f"values of {name}")
            got[m.view] += m.values.array().tolist()
        return got

    caliper.series(0.0, name="mark")
    with RawViewer(server) as early, RawViewer(server) as late:
        attach(early)
        attach(late)

        def subscribe_early():
            try:
                early.expect(lambda m: isinstance(m, w.Views) and any(v["name"] == "loss" for v in m.views),
                             "the new series")
                subscribe(early, 1, "loss")
                subscribe(early, 2, "mark")
            finally:
                subscribed.set()                      # a failed viewer also releases the script

        def wake_and_hold():
            wake()
            if "loss" in ring.views:
                subscribed.wait()

        monkeypatch.setattr(ring, "_wake", wake_and_hold)
        with ThreadPoolExecutor(1) as pool:
            viewer = pool.submit(subscribe_early)
            caliper.series(1.0, name="loss")
            viewer.result()
        # The late viewer proves that the sender holds the value. The mark comes after it, and a viewer gets
        # the values of its first subscription first.
        subscribe(late, 1, "loss")
        assert values(late, "loss", 1.0)["loss"] == [1.0]
        caliper.series(2.0, name="mark")
        assert values(early, "mark", 2.0)["loss"] == [1.0]


def test_a_series_that_another_thread_removes_in_its_first_call_is_listed_again(server, monkeypatch):
    """caliper.remove() can run between the entry of a new series and the read of its state."""
    ring = server.producer.ring
    wake = ring._wake
    removed = []

    def wake_and_remove():
        wake()
        if "loss" in ring.views and not removed:
            removed.append(ring.views["loss"])
            ring.forget("loss")

    monkeypatch.setattr(ring, "_wake", wake_and_remove)
    caliper.series(1.0, name="loss")
    assert ring.views["loss"] is not removed[0]
    assert ring.series["loss"].view is ring.views["loss"] and ring.series["loss"].accepted == 1


@pytest.mark.parametrize("device", DEVICES)
def test_series_backfill_for_a_late_subscriber(server, device):
    # values appended before any viewer connected are retained
    for i in range(3000):
        caliper.series(float(i), name="loss")
    vals = torch.arange(3000, 5000, dtype=torch.float32, device=device)
    for v in vals:
        caliper.series(v, name="loss")                    # 0-d device tensors
    caliper.series(vals[:5], name="loss")                  # one call, five values

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            caliper.flush()                                # the last gathered chunk
            r = await c.subscribe(1, "loss")
            assert r.data_view == {"budget": {"max_backfill": _net.SERIES_RETAIN}}
            got = []
            while sum(len(x) for x in got) < 5005:
                m = await c.expect(w.Series)
                assert m.start == sum(len(x) for x in got) and m.view == "loss"
                got.append(m.values.array().copy())
            allv = np.concatenate(got)
            expect = np.concatenate([np.arange(5000), np.arange(3000, 3005)]).astype(np.float32)
            assert np.array_equal(allv, expect) and m.total == 5005
            # then deltas: new values follow at the next index
            caliper.series(42.0, name="loss")
            m = await c.expect(w.Series)
            assert m.start == 5005 and m.values.array().tolist() == [42.0]
            # a second subscriber with a limited backfill
            await c.send(w.Subscribe(2, "loss", 2, None, {"budget": {"max_backfill": 10}}))
            m = await c.expect(w.Series, pred=lambda m: m.sub == 2)
            assert m.start == 5006 - 10 and len(m.values.array()) == 10
    run(go())


@pytest.mark.gpu
@pytest.mark.skipif(not torch.cuda.is_available(), reason="requires CUDA")
@pytest.mark.parametrize("device", ["cpu", "cuda:0"])
def test_series_with_cuda_default(server, device):
    # A series chunk is host memory, whatever the caller's default device is.
    vals = torch.arange(8, dtype=torch.float32, device=device)
    with torch.device("cuda:0"):
        for v in vals[:4]:
            caliper.series(v, name="loss")                # 0-d tensors
        caliper.series(vals[4:], name="loss")             # one call, four values
        caliper.series([8.0, 9.0], name="loss")           # a list becomes a tensor on the default device

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            with torch.device("cuda:0"):
                caliper.flush()
            await c.subscribe(1, "loss")
            got = []
            while sum(len(x) for x in got) < 10:
                m = await c.expect(w.Series)
                assert m.start == sum(len(x) for x in got) and m.view == "loss"
                got.append(m.values.array().copy())
            assert np.concatenate(got).tolist() == list(range(10))
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_flush_sends_the_last_series_values_before_the_next_tick(server, device):
    # A loop appends a 0-d tensor at every step, and the values of the steps
    # since the last tick wait to be gathered. caliper.flush() right after the
    # loop, before the next tick is due, sends them without another call.
    vals = torch.arange(200, dtype=torch.float32, device=device)

    async def go():
        async with Client(server) as c:
            caliper.series(vals[0], name="share")
            await c.subscribe(1, "share")
            for v in vals[1:]:
                caliper.series(v, name="share")
            caliper.flush()
            got = []
            while sum(len(x) for x in got) < 200:
                m = await c.expect(w.Series)
                assert m.start == sum(len(x) for x in got)
                got.append(m.values.array().copy())
            assert np.array_equal(np.concatenate(got), np.arange(200, dtype=np.float32))
    run(go())


@pytest.mark.gpu
@pytest.mark.skipif(not torch.cuda.is_available(), reason="requires CUDA")
@pytest.mark.parametrize("inside_tick", [False, True])
def test_cuda_series_copy_records_completion_on_its_stream(inside_tick):
    from caliper._net_ring import NetRing

    ring = NetRing()
    ring.tap("loss", 0.0)
    series = ring.series["loss"]
    tick = ring._open_tick(time.perf_counter()) if inside_tick else None
    device = torch.device("cuda:0")
    stream = torch.cuda.Stream(device=device)
    with torch.cuda.stream(stream):
        values = torch.arange(9, device=device, dtype=torch.float32)
        ring._move(series, values, 9, device, [], tick)
    if tick is not None:
        ring._close_tick()
    chunk = series.q[-1]
    assert chunk.event is not None
    chunk.event.synchronize()
    assert chunk.ready()
    assert chunk.buf[:9].tolist() == list(range(9))


# ---------------------------------------------------------------------------
# requests that fail
# ---------------------------------------------------------------------------
def test_bad_requests(server):
    W = torch.randn(32, 32)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            await c.send(w.Subscribe(1, "nope", 1))
            r = await c.expect(w.ViewReply)
            assert r.error["code"] == w.ERR_UNKNOWN_VIEW
            await c.subscribe(2, "w", pump=show)
            for req in ({"index": {"row": [4, 0]}}, {"reduce": {"row": "mean"}},
                        {"source": "other"}, {"budget": {"max_extent": 0}}, {"tile": "row"}):
                await c.send(w.ViewRequest(7, 2, "w", req))
                r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 7)
                assert r.error["code"] == w.ERR_BAD_DATA_VIEW, req
            await c.send(w.ViewRequest(8, 99, "w", {}))
            r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 8)
            assert r.error["code"] == w.ERR_UNKNOWN_SUBSCRIPTION
            await c.send(w.Subscribe(3, "w", 3, None, {"index": {"row": 1}}))
            r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 3)
            assert r.error["code"] == w.ERR_BAD_DATA_VIEW
            # the subscription that failed does not exist; the good one still delivers
            s = await c.expect(w.Snapshot, pump=show)
            assert s.sub == 2
    run(go())


def test_remove_ends_subscriptions(server):
    W = torch.randn(16, 16)
    show = lambda: caliper.show(W, name="gone", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "gone", pump=show)
            await c.expect(w.Snapshot, pump=show)
            caliper.remove("gone")
            # Only a list after the snapshot can confirm removal. The inbox can
            # still hold the empty list from the initial attachment.
            while True:
                v = await c.recv()
                if isinstance(v, w.Views) and all(x["name"] != "gone" for x in v.views):
                    break
            assert v.session == server.session
            assert server.stats()["connections"][0]["subscriptions"] == 0
    run(go())


# ---------------------------------------------------------------------------
# flow control
# ---------------------------------------------------------------------------
def _rss_now_mb() -> float:
    out = subprocess.run(["ps", "-o", "rss=", "-p", str(os.getpid())], capture_output=True,
                         text=True).stdout
    return int(out.strip()) / 1024


def _memory_now_mb():
    """The RSS and the physical footprint in MB, sampled together."""
    from _platform import footprint_mb
    return _rss_now_mb(), footprint_mb()


def _storage_check(server, monkeypatch):
    """Track the snapshots that the producer retains across training passes."""
    from caliper._net_ring import STAGE_SETS

    retained = _net.Retained
    live = weakref.WeakValueDictionary()

    def record(*args, **kwargs):
        item = retained(*args, **kwargs)
        live[id(item)] = item
        return item

    monkeypatch.setattr(_net, "Retained", record)

    def check(*names):
        gc.collect()
        with server.ring.lock:
            expected = set()
            for name in names:
                view = server.ring.views[name]
                group, = view.groups.values()
                assert set(view.retained) == {group.key}
                latest = view.retained[group.key]
                assert latest.seq == view.seq
                expected.add(id(latest))
                assert 0 < len(group.stages) <= STAGE_SETS
                assert not any(stage.busy for stage in group.stages)
            assert set(live) == expected
        # Keep the process samples for diagnosis. Allocation and reuse vary by host.
        print("RSS and physical footprint (MB)", _memory_now_mb())

    return check


async def _training_pass(train, *args):
    """Join the worker before the reader can close its subscriptions."""
    stopped = threading.Event()
    worker = asyncio.create_task(asyncio.to_thread(train, stopped, *args))
    try:
        await asyncio.shield(worker)
    finally:
        stopped.set()
        await worker


@pytest.mark.parametrize("device", DEVICES)
def test_slow_viewer_latest_wins(server, device, cadence, monkeypatch):
    """The writer can block while training continues. Only the latest offer waits."""
    W = torch.randn(1024, 1024, device=device)
    check = _storage_check(server, monkeypatch)

    def show():
        with server.ring.immediate_publish():
            assert caliper.show(W, name="big", rate=0)
        cadence()

    def train(stopped, pulse=None):
        for row in W:
            if stopped.is_set():
                return
            row.add_(1e-3)
            show()
            if pulse is not None:
                pulse()

    async def go():
        async with Client(server, max_queue=1) as c:
            caliper.show(W, name="big", rate=0)
            await subscribe_and_join(server, c, monkeypatch, 1, "big",
                                     data_view={"budget": {"max_extent": 1024}}, max_rate=240)
            show()
            latest = await c.expect(w.Snapshot)
            received = 1

            async def receive_snapshot():
                nonlocal received, latest
                while True:
                    msg = await c.recv()
                    if isinstance(msg, w.Snapshot):
                        assert msg.seq > latest.seq
                        latest = msg
                        received += 1
                        return

            async def drain():
                while True:
                    await receive_snapshot()

            async with asyncio.TaskGroup() as tasks:
                reader = tasks.create_task(drain())
                await _training_pass(train)
                reader.cancel()

            loop = asyncio.get_running_loop()

            def pulse():
                # A viewer can still send while its receive queue is full.
                asyncio.run_coroutine_threadsafe(c.send(w.Ping(0)), loop).result()

            c.ws.transport.pause_reading()
            try:
                await _wait_for_stall(server, show, replacements=1)
                initial, = server.stats()["connections"]
                check("big")
                for passes in (1, 2):
                    for _ in range(passes):
                        await _training_pass(train, pulse)
                    await _wait_for_stall(server, show, replacements=1)
                    check("big")
                stats = server.stats()
                stalled, = stats["connections"]
                assert stalled["superseded"] > initial["superseded"]
                # Account for every publication. The kernel can accept more
                # data even after the first write that blocks.
                sent = stalled["snapshots_sent"]
                pending = stats["producer"]["published"] - sent - stalled["superseded"]
                assert pending in (0, 1)
                seq_last = stats["views"]["big"]["seq"]
            finally:
                c.ws.transport.resume_reading()
            # Read the writes already in flight. No stale snapshot can
            # precede the latest one after these writes.
            while received < sent:
                await receive_snapshot()
            if pending:
                await receive_snapshot()
            assert latest.view == "big" and latest.seq == seq_last
    run(go())


def test_series_coalesced_never_dropped(server):
    async def go():
        async with Client(server) as c:
            caliper.series(0.0, name="s")
            start = time.monotonic()
            await c.subscribe(1, "s", max_rate=5)       # at most 5 messages a second
            n = 20_000
            for i in range(1, n):
                caliper.series(float(i), name="s")
            got = []
            while sum(len(x) for x in got) < n:
                m = await c.expect(w.Series)
                got.append(m.values.array().copy())
            elapsed = time.monotonic() - start
            assert np.array_equal(np.concatenate(got), np.arange(n, dtype=np.float32))
            # Coalesced: max_rate=5 lets at most one message go every 0.2 s, and every message
            # counted here went out after the subscription and arrived before the end.
            assert len(got) <= 1 + 5 * elapsed, (len(got), elapsed)
    run(go())


def test_two_viewers_share_a_group(server):
    W = torch.randn(64, 64)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as a, Client(server) as b:
            await a.subscribe(1, "w", pump=show)
            await b.subscribe(5, "w", pump=show)
            sa = await a.expect(w.Snapshot, pump=show)
            sb = await b.expect(w.Snapshot, pump=show)
            assert (sa.sub, sb.sub) == (1, 5)
            assert server.stats()["views"]["w"]["groups"] == 1
    run(go())


# ---------------------------------------------------------------------------
# events
# ---------------------------------------------------------------------------
def test_events_reach_python(server):
    seen, threads = [], []
    delivered = threading.Event()

    @server.on_event
    def handler(ev):
        seen.append(ev)
        threads.append(threading.current_thread().name)
        if len(seen) == 2:
            delivered.set()

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            await c.send(w.Event("w", "select", {"rows": [1, 5], "cols": [0, 3]}, sub=1, seq=4))
            await c.send(w.Event("w", "pick", {"row": 2, "col": 1, "value": 0.5}))
            await c.send(w.Ping(1))
            await c.expect(w.Pong)
    run(go())
    delivered.wait()
    assert len(seen) == 2
    assert [e["type"] for e in seen] == ["select", "pick"]
    assert seen[0]["detail"] == {"rows": [1, 5], "cols": [0, 3]} and seen[0]["seq"] == 4
    assert set(threads) == {"caliper.events"}
    evs = server.events()
    assert [e["type"] for e in evs] == ["select", "pick"] and server.events() == []
    assert server.remove_event_handler(handler)


def test_event_handler_errors_do_not_stop_delivery(server):
    got = []
    delivered = threading.Event()
    server.on_event(lambda ev: 1 / 0)

    @server.on_event
    def record(ev):
        got.append(ev)
        if len(got) == 3:
            delivered.set()

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            for i in range(3):
                await c.send(w.Event("v", "hover", {"row": i, "col": 0}))
            await c.send(w.Ping(1))
            await c.expect(w.Pong)
    with pytest.warns(RuntimeWarning):
        run(go())
        delivered.wait()
        assert len(got) == 3


@pytest.fixture
def viewer_closed(server, monkeypatch):
    closed = threading.Event()
    close = _net.Link.close

    def record_close(link):
        close(link)
        if link.p is server.producer:
            closed.set()

    monkeypatch.setattr(_net.Link, "close", record_close)
    return closed


def test_event_queue_is_bounded(server, viewer_closed):
    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            for i in range(w.MAX_QUEUED_EVENTS + 50):
                await c.send(w.Event("v", "hover", {"step": i}))
            await c.send(w.Ping(1))
            await c.expect(w.Pong)
    run(go())
    viewer_closed.wait()
    assert server.counters["connections"] == 1 and not server.producer.links
    evs = server.events()
    assert len(evs) == w.MAX_QUEUED_EVENTS and evs[-1]["detail"] == {"step": w.MAX_QUEUED_EVENTS + 49}


class _EventArrival:
    """Wait for event markers after the producer queues them."""

    def __init__(self, server):
        self._lock = threading.Lock()
        self._seen: set[tuple[str, int]] = set()
        self._waiting: dict[tuple[str, int], tuple[asyncio.AbstractEventLoop, asyncio.Event]] = {}
        self._server = server
        server.on_event(self._record)

    def _record(self, ev: dict) -> None:
        detail = ev["detail"]
        key = (detail["who"], detail["step"])
        with self._lock:
            self._seen.add(key)
            waiter = self._waiting.pop(key, None)
        if waiter is not None:
            loop, ready = waiter
            loop.call_soon_threadsafe(ready.set)

    async def wait(self, who: str, step: int) -> None:
        key = (who, step)
        ready = asyncio.Event()
        loop = asyncio.get_running_loop()
        with self._lock:
            if key in self._seen:
                return
            self._waiting[key] = (loop, ready)
        await ready.wait()

    def close(self) -> None:
        self._server.remove_event_handler(self._record)


async def _send_events(client: Client, arrival: _EventArrival, who: str, start: int, stop: int) -> None:
    chunk = w.MAX_QUEUED_EVENTS // 2
    for begin in range(start, stop, chunk):
        end = min(begin + chunk, stop)
        for step in range(begin, end):
            await client.send(w.Event("v", "hover", {"who": who, "step": step}))
        await arrival.wait(who, end - 1)


@pytest.mark.parametrize("quiet_count, busy_count", [
    (2, w.MAX_QUEUED_EVENTS - 1),
    (1, w.MAX_QUEUED_EVENTS),
    (1, w.MAX_QUEUED_EVENTS + 1),
])
def test_event_limit_per_connection(server, quiet_count, busy_count):
    arrival = _EventArrival(server)

    async def go():
        async with Client(server) as quiet, Client(server) as busy:
            await quiet.expect(w.Views)
            await busy.expect(w.Views)
            await _send_events(quiet, arrival, "quiet", 0, quiet_count)
            await _send_events(busy, arrival, "busy", 0, busy_count)
            evs = server.events()
            quiet_evs = [e for e in evs if e["detail"]["who"] == "quiet"]
            busy_evs = [e for e in evs if e["detail"]["who"] == "busy"]
            assert [e["detail"]["step"] for e in quiet_evs] == list(range(quiet_count))
            busy_kept = min(busy_count, w.MAX_QUEUED_EVENTS)
            assert [e["detail"]["step"] for e in busy_evs] == list(range(busy_count - busy_kept, busy_count))
            assert len({e["connection"] for e in quiet_evs}) == 1
            assert len({e["connection"] for e in busy_evs}) == 1
            assert quiet_evs[0]["connection"] != busy_evs[0]["connection"]
            assert server.events() == []
    try:
        run(go())
    finally:
        arrival.close()


def test_events_keep_arrival_order_across_connections(server):
    arrival = _EventArrival(server)

    async def go():
        async with Client(server) as a, Client(server) as b:
            await a.expect(w.Views)
            await b.expect(w.Views)
            interleaved = [("a", 0), ("b", 0), ("a", 1), ("b", 1), ("a", 2), ("b", 2)]
            for who, step in interleaved:
                client = a if who == "a" else b
                await client.send(w.Event("v", "hover", {"who": who, "step": step}))
                await arrival.wait(who, step)
            first = server.events()
            assert [(e["detail"]["who"], e["detail"]["step"]) for e in first] == interleaved

            await a.send(w.Event("v", "hover", {"who": "a", "step": 10}))
            await arrival.wait("a", 10)
            await b.send(w.Event("v", "hover", {"who": "b", "step": 10}))
            await arrival.wait("b", 10)
            await a.send(w.Event("v", "hover", {"who": "a", "step": 11}))
            await arrival.wait("a", 11)
            await _send_events(b, arrival, "b", 11, 11 + w.MAX_QUEUED_EVENTS)
            await a.send(w.Event("v", "hover", {"who": "a", "step": 12}))
            await arrival.wait("a", 12)
            second = server.events()
            expected = (
                [("a", 10), ("a", 11)]
                + [("b", i) for i in range(11, 11 + w.MAX_QUEUED_EVENTS)]
                + [("a", 12)]
            )
            assert [(e["detail"]["who"], e["detail"]["step"]) for e in second] == expected
    try:
        run(go())
    finally:
        arrival.close()


def test_closed_connection_events_stay_until_read(server, monkeypatch):
    arrival = _EventArrival(server)

    async def go():
        loop = asyncio.get_running_loop()
        a_closed = asyncio.Event()
        orig_close = _net.Link.close

        def record_close(link):
            orig_close(link)
            if link.p is server.producer:
                loop.call_soon_threadsafe(a_closed.set)

        monkeypatch.setattr(_net.Link, "close", record_close)
        async with Client(server) as b:
            await b.expect(w.Views)
            async with Client(server) as a:
                await a.expect(w.Views)
                await _send_events(a, arrival, "a", 0, 2)
            await a_closed.wait()
            assert len(server.producer.links) == 1
            await _send_events(b, arrival, "b", 0, w.MAX_QUEUED_EVENTS + 1)
            evs = server.events()
            expected = [("a", 0), ("a", 1)] + [("b", i) for i in range(1, w.MAX_QUEUED_EVENTS + 1)]
            assert [(e["detail"]["who"], e["detail"]["step"]) for e in evs] == expected
            assert server.events() == []
            assert not server.producer.events
    try:
        run(go())
    finally:
        arrival.close()


class _CloseCounter:
    """Wait for producer connections to finish closing."""

    def __init__(self, server, monkeypatch):
        self._lock = threading.Lock()
        self._closed = 0
        self._waiters: list[tuple[int, asyncio.AbstractEventLoop, asyncio.Event]] = []
        orig_close = _net.Link.close

        def record_close(link):
            orig_close(link)
            if link.p is not server.producer:
                return
            with self._lock:
                self._closed += 1
                ready = [waiter for waiter in self._waiters if self._closed >= waiter[0]]
                self._waiters = [waiter for waiter in self._waiters if self._closed < waiter[0]]
            for _, loop, ev in ready:
                loop.call_soon_threadsafe(ev.set)

        monkeypatch.setattr(_net.Link, "close", record_close)

    async def wait(self, count: int) -> None:
        ready = asyncio.Event()
        loop = asyncio.get_running_loop()
        with self._lock:
            if self._closed >= count:
                return
            self._waiters.append((count, loop, ready))
        await ready.wait()


def test_closed_connection_events_capped_at_one_queue(server, monkeypatch):
    arrival = _EventArrival(server)
    closes = _CloseCounter(server, monkeypatch)
    limit = w.MAX_QUEUED_EVENTS

    async def go():
        per_conn = limit // 4
        conn_count = 8
        sent = []
        for idx in range(conn_count):
            who = f"c{idx}"
            async with Client(server) as client:
                await client.expect(w.Views)
                await _send_events(client, arrival, who, 0, per_conn)
            await closes.wait(idx + 1)
            sent.extend((who, step) for step in range(per_conn))
        assert not server.producer.links
        evs = server.events()
        assert len(evs) == limit
        assert [(e["detail"]["who"], e["detail"]["step"]) for e in evs] == sent[-limit:]
        assert server.events() == []
        assert not server.producer.events

        # Out-of-arrival-order close still drops the oldest events by arrival order.
        batch = (limit * 3) // 8
        async with Client(server) as early:
            await early.expect(w.Views)
            async with Client(server) as late:
                await late.expect(w.Views)
                await _send_events(early, arrival, "early", 0, batch)
                await _send_events(late, arrival, "late", 0, batch)
                await _send_events(early, arrival, "early", batch, 2 * batch)
                await _send_events(late, arrival, "late", batch, 2 * batch)
            await closes.wait(conn_count + 1)
        await closes.wait(conn_count + 2)
        assert not server.producer.links
        out_of_order = (
            [("early", step) for step in range(batch)]
            + [("late", step) for step in range(batch)]
            + [("early", step) for step in range(batch, 2 * batch)]
            + [("late", step) for step in range(batch, 2 * batch)]
        )
        evs = server.events()
        assert len(evs) == limit
        assert [(e["detail"]["who"], e["detail"]["step"]) for e in evs] == out_of_order[-limit:]
        assert server.events() == []
        assert not server.producer.events
    try:
        run(go())
    finally:
        arrival.close()


def test_closed_connection_events_interleave_with_open_connections(server, monkeypatch):
    arrival = _EventArrival(server)
    closes = _CloseCounter(server, monkeypatch)
    limit = w.MAX_QUEUED_EVENTS

    async def go():
        c1_count = (limit * 3) // 4
        c2_count = limit // 2
        async with Client(server) as open_c:
            await open_c.expect(w.Views)
            await open_c.send(w.Event("v", "hover", {"who": "open", "step": 0}))
            await arrival.wait("open", 0)

            async with Client(server) as c1:
                await c1.expect(w.Views)
                await _send_events(c1, arrival, "c1", 0, c1_count)
            await closes.wait(count=1)

            await open_c.send(w.Event("v", "hover", {"who": "open", "step": 1}))
            await arrival.wait("open", 1)

            async with Client(server) as c2:
                await c2.expect(w.Views)
                await _send_events(c2, arrival, "c2", 0, c2_count)
            await closes.wait(count=2)

            await open_c.send(w.Event("v", "hover", {"who": "open", "step": 2}))
            await arrival.wait("open", 2)

            assert len(server.producer.links) == 1
            evs = server.events()
            dropped = c1_count + c2_count - limit
            expected = (
                [("open", 0)]
                + [("c1", step) for step in range(dropped, c1_count)]
                + [("open", 1)]
                + [("c2", step) for step in range(c2_count)]
                + [("open", 2)]
            )
            assert [(e["detail"]["who"], e["detail"]["step"]) for e in evs] == expected
            assert server.events() == []
        await closes.wait(count=3)
        assert not server.producer.links
        assert not server.producer.events
    try:
        run(go())
    finally:
        arrival.close()


def test_close_waits_for_event_handler_in_progress_and_skips_queued_work(server, mode):
    inside = threading.Event()
    release = threading.Event()
    finished = threading.Event()
    in_complete = threading.Event()
    seen_first, seen_second = [], []

    @server.on_event
    def first(ev):
        seen_first.append(ev["detail"]["step"])
        inside.set()
        release.wait()
        finished.set()

    @server.on_event
    def second(ev):
        seen_second.append(ev["detail"]["step"])

    orig_complete = server._complete_end

    def hooked_complete():
        in_complete.set()
        orig_complete()

    server._complete_end = hooked_complete

    async def send_two():
        async with Client(server) as c:
            await c.expect(w.Views)
            await c.send(w.Event("v", "hover", {"step": 0}))
            await c.send(w.Event("v", "hover", {"step": 1}))
            await c.send(w.Ping(1))
            await c.expect(w.Pong)

    run(send_two())
    inside.wait()

    finished_before_close = []

    def run_close():
        server.close()
        finished_before_close.append(finished.is_set())

    closer = threading.Thread(target=run_close)
    try:
        closer.start()
        in_complete.wait()
    finally:
        release.set()
        closer.join()
    assert finished_before_close == [True]
    assert seen_first == [0]
    assert seen_second == []
    thread = server._events_thread
    assert thread is not None and not thread.is_alive()
    server.on_event(lambda ev: None)
    assert server._events_thread is thread and not thread.is_alive()

    fresh = caliper.serve(port=0)
    fresh.close()
    fresh.on_event(lambda ev: None)
    assert fresh._events_thread is None


def test_event_handler_calling_close_does_not_deadlock(server):
    closed_from_handler = threading.Event()

    @server.on_event
    def close_on_event(ev):
        server.close()
        closed_from_handler.set()

    server.producer.event(types.SimpleNamespace(id=1), w.Event("v", "hover", {"step": 0}))
    closed_from_handler.wait()
    server._ended.wait()
    server._thread.join()
    assert server.closed
    assert server._events_thread is not None and not server._events_thread.is_alive()


# Two events queue on caliper.events with two handlers. The first handler runs a CPU tensor matmul
# while interpreter exit starts. Neither the second handler nor the queued event may start after
# close begins.
EXIT_DURING_EVENTS = r"""
import atexit, contextlib, io, os, signal, sys, threading
from types import SimpleNamespace

inside, closing, in_op = threading.Event(), threading.Event(), threading.Event()
waiting, signalled = threading.Event(), threading.Event()
started, complete = [], []

@atexit.register                                    # before the import, thus after the hooks of caliper
def threads():
    left = [t.name for t in threading.enumerate() if t.name in ("caliper.net", "caliper.events")]
    os.write(1, b"threads left: %d\n" % len(left))
    if left:
        closing.set()
        in_op.wait()

import torch, caliper
from caliper import _wire

torch.set_num_threads(1)
a = torch.ones((1536, 1536), dtype=torch.float32)
b = torch.ones((1536, 1536), dtype=torch.float32)
expect_native, stop_script, stop_close, stop_wait = sys.argv[1:]
with contextlib.redirect_stdout(io.StringIO()):     # the link has a token
    server = caliper.serve()
assert (type(server).__name__ == "NativeServer") == (expect_native == "1")

def stop(name):
    if name:
        os.kill(os.getpid(), getattr(signal, name))

def first(ev):
    started.append(("first", ev["detail"]["step"]))
    inside.set()
    closing.wait()
    in_op.set()
    out = torch.matmul(a, b)                        # releases and reacquires the GIL in C++
    complete.append(float(out[0, 0]))

def second(ev):
    started.append(("second", ev["detail"]["step"]))

server.on_event(first)
server.on_event(second)

def complete_end(first_fn=server._complete_end):
    if stop_close:
        waiting.wait()
    if not stop_wait:
        closing.set()
        in_op.wait()
    stop(stop_close)
    signalled.set()
    first_fn()

def ended(wait=server._ended.wait):
    waiting.set()
    if stop_wait and not closing.is_set():
        # A signal can reach a worker and leave the main thread asleep. Wake it after the signal
        # even if Python has not yet raised KeyboardInterrupt and entered this wait again.
        signalled.wait()
        closing.set()
        in_op.wait()
        stop(stop_wait)
    wait()

class Last:
    # Python deletes this object after its exit began. A thread that wants the GIL then ends. On
    # Linux it ends inside a C++ destructor, and that ends the process.
    def __del__(self, os=os, sys=sys, started=started, complete=complete, lock=threading.Lock()):
        os.write(1, b"%d of %d events complete\n" % (len(complete), len(started)))
        if len(complete) < len(started) and sys.platform == "linux":
            lock.acquire(); lock.acquire()

server._complete_end, server._ended.wait = complete_end, ended
caliper.last = Last()
link = SimpleNamespace(id=1)
server.producer.event(link, _wire.Event("v", "hover", {"step": 0}))
server.producer.event(link, _wire.Event("v", "hover", {"step": 1}))
inside.wait()
stop(stop_script)
"""


@pytest.mark.parametrize("stops, status", [
    (("", "", ""), 0),
    (("SIGTERM", "SIGTERM", ""), 128 + signal.SIGTERM),
    (("SIGTERM", "SIGINT", ""), 128 + signal.SIGTERM),
    (("", "SIGINT", "SIGINT"), 0),                  # Python: the script itself had ended
    (("SIGINT", "SIGINT", "SIGINT"), -signal.SIGINT),
], ids=["end", "SIGTERM twice", "SIGTERM and SIGINT", "SIGINT twice after the end", "SIGINT three times"])
def test_the_end_of_a_script_waits_for_events_in_progress(mode, tmp_path, stops, status):
    if any(stops) and not posix_processes:
        pytest.skip("POSIX process signals")
    env = {
        **os.environ,
        "CALIPER_DATA_DIR": str(tmp_path),
        "CALIPER_TEST_RUN": "1",
        "OMP_NUM_THREADS": "1",
        "PYTHONPATH": str(PKG.parent),
    }
    out = subprocess.run(
        [sys.executable, "-c", EXIT_DURING_EVENTS, "1" if mode == "native" else "0", *stops],
        text=True, capture_output=True, env=env,
    )
    assert "terminate called" not in out.stderr
    assert out.stdout == "threads left: 0\n1 of 1 events complete\n", out.stderr
    assert out.returncode == status, out.stderr
    assert ("KeyboardInterrupt" in out.stderr) == ("SIGINT" in stops), out.stderr


# ---------------------------------------------------------------------------
# shutdown
# ---------------------------------------------------------------------------
@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
@pytest.mark.parametrize("end, reason", [
    ("sigterm", w.BYE_CANCELLED), ("exception", w.BYE_ERROR), ("exit", w.BYE_NORMAL),
])
def test_interpreter_ends_the_stream(mode, tmp_path, end, reason):
    code = """
import caliper, contextlib, os, select, signal, sys
with contextlib.redirect_stdout(sys.stderr):
    server = caliper.serve()
# Python runs the handler of a signal between two bytecodes. A signal that arrives directly before a
# read thus does not end that read. The signal also writes to this pipe, and that ends the wait below.
woken, wake = os.pipe()
os.set_blocking(wake, False)                        # set_wakeup_fd refuses a blocking descriptor
signal.set_wakeup_fd(wake)
print(server.port, server.token, flush=True)
select.select([sys.stdin, woken], [], [])
if sys.stdin.readline().strip() == "exception":
    raise RuntimeError("producer failed")
"""
    env = {**os.environ, "CALIPER_DATA_DIR": str(tmp_path), "PYTHONPATH": str(PKG.parent)}
    with subprocess.Popen([sys.executable, "-c", code], env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as child:
        port, token = child.stdout.readline().split()
        with RawViewer(types.SimpleNamespace(port=int(port), _control_token=token)) as viewer:
            viewer.send(w.Hello("viewer"))
            viewer.expect(lambda m: isinstance(m, w.Views), "attachment")
            if end == "sigterm":
                child.terminate()
            else:
                print(end, file=child.stdin, flush=True)
            bye = viewer.expect(lambda m: isinstance(m, w.Bye), "interpreter end")
            assert bye.reason == reason
            if end == "exception":
                assert bye.message == "producer failed"
            assert viewer.next() is None
            assert viewer.close_code == (w.CLOSE_NORMAL if end == "exit" else w.CLOSE_GOING_AWAY)
        assert child.wait() == {"sigterm": 128 + signal.SIGTERM, "exception": 1, "exit": 0}[end]
    assert not list((tmp_path / "streams").glob("*.json"))


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
def test_a_script_keeps_its_own_sigterm_handler(mode):
    previous = signal.signal(signal.SIGTERM, signal.SIG_IGN)
    try:
        with caliper.serve():
            assert signal.getsignal(signal.SIGTERM) == signal.SIG_IGN
        assert signal.getsignal(signal.SIGTERM) == signal.SIG_IGN
    finally:
        signal.signal(signal.SIGTERM, previous)


def test_close_with_a_viewer_connected(mode):
    server = caliper.serve()
    port = server.port
    W = torch.randn(32, 32)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "w", pump=show)
            closing = asyncio.create_task(asyncio.to_thread(caliper.close))
            bye = await c.expect(w.Bye)
            assert bye.reason == w.BYE_NORMAL
            with pytest.raises(ConnectionClosed):
                while True:
                    await c.ws.recv()
            await closing
            return c.ws.close_code
    assert run(go()) == w.CLOSE_NORMAL
    assert server.closed and caliper._server is None
    with pytest.raises(OSError):
        socket.create_connection(("127.0.0.1", port), timeout=None).close()
    server._thread.join()
    assert not any(t.name == "caliper.net" and t.is_alive() for t in threading.enumerate())
    gc.collect()
    assert caliper.show(W, name="w") is False          # no route left


def test_viewer_disconnect_detaches(server, viewer_closed):
    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            assert server.transport.attached()
    run(go())
    viewer_closed.wait()
    assert not server.transport.attached()


# ---------------------------------------------------------------------------
# stress: abrupt viewers, shutdown under load, floods, memory
# ---------------------------------------------------------------------------
DEV = "mps" if MPS else "cpu"


async def _write_blocked(server):
    """Check the writer independently of the snapshot rate."""
    if hasattr(server, "nio"):
        def probe():
            # A control frame has no subscription interval. On an existing
            # listener, listen() waits for the sender loop. stats() acquires
            # its lock after that loop has pumped every connection.
            conn, = server.stats()["connections"]
            if not conn["control_frames"]:
                assert server.nio.send(conn["id"], w.encode(w.Pong(0)))
            assert server.nio.listen(server.port) == server.port
            conns = server.stats()["connections"]
            assert conns, "viewer disconnected before shutdown"
            return bool(conns[0]["control_frames"])

        return await asyncio.to_thread(probe)

    async def paused():
        # The transport calls pause_writing when the writer must drain.
        conns = server._listener.conns
        assert conns, "viewer disconnected before shutdown"
        ws, = conns
        return ws.paused

    return await asyncio.wrap_future(asyncio.run_coroutine_threadsafe(paused(), server._loop))


async def _wait_for_stall(server, show, replacements):
    """Observe replacement while a socket write is blocked."""
    baseline = None
    while True:
        show()
        if not await _write_blocked(server):
            baseline = None
            continue
        conns = server.stats()["connections"]
        assert conns, "viewer disconnected during the stall"
        count = conns[0].get("superseded", 0)
        if baseline is None:
            baseline = count
        elif count - baseline >= replacements:
            return


def test_viewer_resets_in_the_middle_of_a_frame(server, monkeypatch):
    producer = server.producer
    join = producer.join
    disconnected = threading.Event()

    def subscribe_and_show(viewer, name, tensor, data_view=None, max_rate=None):
        def record_join(link, sub):
            join(link, sub)
            if sub.view == "big":
                close = link.close

                def record_close():
                    close()
                    disconnected.set()

                monkeypatch.setattr(link, "close", record_close)
            signal.sendall(b"J")

        viewer.send(w.Hello("viewer"))
        assert isinstance(viewer.next(), w.Welcome)
        viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached VIEWS")
        caliper.show(tensor, name=name, rate=0)  # The first call registers the offer.
        viewer.expect(lambda m: isinstance(m, w.Views) and any(
            v["name"] == name and v["sources"] for v in m.views), f"VIEWS with {name}")
        ready, signal = socket.socketpair()
        with ready, signal, monkeypatch.context() as hooks:
            hooks.setattr(producer, "join", record_join)
            viewer.send(w.Subscribe(1, name, 1, max_rate=max_rate, data_view=data_view))
            reply = viewer.expect(lambda m: isinstance(m, w.ViewReply) and m.request_id == 1, "VIEW_REPLY")
            assert reply.error is None
            # VIEW_REPLY can precede the group join. Answer PINGs until the join completes.
            while ready not in select.select([ready, viewer.s], [], [])[0]:
                assert viewer.next() is not None, "closed before the group join"
            assert ready.recv(1) == b"J"
        assert server.ring.snapshot_subscriptions([name])
        with server.ring.immediate_publish():
            assert caliper.show(tensor, name=name, rate=0)

    big = torch.randn(2048, 2048, device=DEV)
    with RawViewer(server) as viewer:
        subscribe_and_show(viewer, "big", big, {"budget": {"max_extent": big.shape[0]}}, max_rate=240.0)
        viewer.reset_mid_snapshot()
        for _ in range(50):
            caliper.show(big, name="big", rate=0)

    disconnected.wait()
    connections = server.stats()["connections"]
    assert not connections

    small = torch.randn(64, 64, device=DEV)
    with RawViewer(server) as viewer:
        subscribe_and_show(viewer, "small", small)
        sn = viewer.expect(lambda m: isinstance(m, w.Snapshot) and m.view == "small" and m.sub == 1,
                           "the small snapshot")
        assert sn.data.array().shape == (64, 64)


@pytest.mark.parametrize("mode", ["python"], indirect=True)
def test_ready_writer_runs_when_another_snapshot_arrives_during_publication(server, monkeypatch):
    """The writer and the pump share a loop. A busy producer must let the writer run."""
    published = threading.Event()
    queued = threading.Event()
    deliver = server.producer.deliver

    def publish(pending):
        deliver(pending)
        # Hold the pump after it wakes the writer until the next snapshot is ready.
        if not published.is_set():
            published.set()
            queued.wait()

    def show(data):
        with server.ring.immediate_publish():
            assert caliper.show(data, name="values", rate=0)

    async def go():
        async with Client(server) as viewer:
            first = torch.zeros(2, 2)
            caliper.show(first, name="values")  # Register the offer before the subscription.
            await subscribe_and_join(server, viewer, monkeypatch, 1, "values")
            monkeypatch.setattr(server.producer, "deliver", publish)
            try:
                show(first)
                published.wait()
                show(torch.ones_like(first))
            finally:
                queued.set()
            snapshot = await viewer.expect(w.Snapshot)
            assert np.array_equal(snapshot.data.array(), first.numpy())

    run(go())


@pytest.mark.parametrize("end_request", ["drain", "abort", "second-stop"])
def test_shutdown_with_frames_queued(server, mode, end_request):
    abort = end_request != "drain"
    port = server.port
    W = torch.randn(2048, 2048, device=DEV)
    show = lambda: caliper.show(W, name="big", rate=0)  # noqa: E731

    async def go():
        async with Client(server, max_queue=1) as c:
            await c.subscribe(1, "big", {"budget": {"max_extent": 2048}}, max_rate=240, pump=show)
            await c.expect(w.Snapshot, pump=show)
            c.ws.transport.pause_reading()
            try:
                await _wait_for_stall(server, show, replacements=1)
                final = server.stats()["views"]["big"]["seq"]
                if end_request == "second-stop":
                    with pytest.raises(SystemExit):
                        caliper._terminate(signal.SIGTERM, None)
                closing = asyncio.create_task(asyncio.to_thread(caliper.close))
                await asyncio.to_thread(server._ending.wait)
                if abort:
                    if end_request == "second-stop" and mode == "python":
                        # Queue both wakes before the transport drops its buffer.
                        def repeat_stop():
                            caliper._terminate(signal.SIGTERM, None)
                            caliper._terminate(signal.SIGTERM, None)

                        server._loop.call_soon_threadsafe(repeat_stop)
                    elif end_request == "second-stop":
                        caliper._terminate(signal.SIGTERM, None)
                    else:
                        await asyncio.to_thread(server.abort)
                    # Keep the peer open until the local abort takes effect.
                    await closing
                    c.ws.transport.abort()
                else:
                    c.ws.transport.resume_reading()
                    snapshot = await c.expect(w.Snapshot, lambda m: m.seq == final)
                    assert snapshot.seq == final
                    assert (await c.expect(w.Bye)).reason == w.BYE_NORMAL
            finally:
                c.ws.transport.resume_reading()
            await closing
    run(go())
    end = server.stats()["last_close"]
    assert end["requested_reason"] == (w.BYE_CANCELLED if end_request == "second-stop" else w.BYE_NORMAL)
    assert end["delivery"] == ("lost" if abort else "sent")
    assert (end["unsent_bytes"] > 0) == abort
    assert server.closed and caliper._server is None
    with pytest.raises(OSError):
        socket.create_connection(("127.0.0.1", port), timeout=None).close()
    server._thread.join()
    assert not any(t.name == "caliper.net" and t.is_alive() for t in threading.enumerate())


def test_flood_of_control_messages(server, monkeypatch):
    """Training can proceed while a control request waits for processing."""
    W = torch.randn(64, 64, device=DEV)
    requests = range(5_000)
    rows = range(5_000)
    producer = server.producer
    subscribe = _net.Link.subscribe
    event = producer.event
    subscribe_entered = Future()
    release_subscribe = threading.Event()
    event_entered = Future()
    release_event = threading.Event()
    last_event = Future()

    def hold_subscribe(link, msg):
        if link.p is producer and msg.request_id == requests.start:
            # Pause before SUBSCRIBE takes any lock that training needs.
            subscribe_entered.set_result(None)
            release_subscribe.wait()
        subscribe(link, msg)

    def record_event(link, msg):
        if msg.detail == {"row": rows.start, "col": 0}:
            event_entered.set_result(None)
            release_event.wait()
        event(link, msg)
        if msg.detail == {"row": rows[-1], "col": 0}:
            last_event.set_result(None)

    def offer():
        # A flood checks snapshot acceptance independently of tick pacing.
        with caliper.LOCK, server.ring.immediate_publish():
            assert caliper.show(W, name="w", rate=0) is True

    async def go():
        async with Client(server, max_queue=4096) as c:
            caliper.show(W, name="w", rate=0)
            await subscribe_and_join(server, c, monkeypatch, 1, "w")

            async def receive():
                msg = await c.recv()
                assert not isinstance(msg, (w.Error, w.Bye)), msg
                return msg

            async def send_remaining(messages):
                for msg in messages:
                    await c.send(msg)

            async def offer_during_burst(tasks, messages, entered, release):
                try:
                    # Let the first callback enter before the burst can fill the queue.
                    await c.send(next(messages))
                    await asyncio.shield(asyncio.wrap_future(entered))
                    await c.send(next(messages))
                    tasks.create_task(send_remaining(messages))
                    await asyncio.to_thread(offer)
                finally:
                    release.set()

            async def read_subscription_replies():
                # Pending SUBSCRIBEs can fill the native input queue. Read each
                # reply before the EVENT burst so it can use the full queue.
                pending = set(requests)
                while pending:
                    msg = await receive()
                    if isinstance(msg, w.ViewReply):
                        pending.remove(msg.request_id)

            def event_messages():
                for i in rows:
                    yield w.Event("w", "hover", {"row": i, "col": 0})
                yield w.Ping(9)

            pong = asyncio.Event()

            async def read_during_events():
                while True:
                    msg = await receive()
                    if isinstance(msg, w.Pong):
                        assert msg.nonce == 9
                        pong.set()

            with monkeypatch.context() as hooks:
                hooks.setattr(_net.Link, "subscribe", hold_subscribe)
                hooks.setattr(producer, "event", record_event)
                async with asyncio.TaskGroup() as tasks:
                    tasks.create_task(read_subscription_replies())
                    subscriptions = (w.Subscribe(1 + i % 50, "w", i, 30.0) for i in requests)
                    await offer_during_burst(tasks, subscriptions, subscribe_entered, release_subscribe)

                async with asyncio.TaskGroup() as tasks:
                    reader = tasks.create_task(read_during_events())
                    await offer_during_burst(tasks, event_messages(), event_entered, release_event)
                    await pong.wait()
                    # The native sender can answer PING before Python processes the last EVENT.
                    await asyncio.shield(asyncio.wrap_future(last_event))
                    reader.cancel()
                assert [ev["detail"] for ev in server.events()] == [
                    {"row": i, "col": 0} for i in rows[-w.MAX_QUEUED_EVENTS:]
                ]

    run(go())


def test_memory_flat_long_run(server, cadence, monkeypatch):
    W = torch.randn(1024, 1024, device=DEV)
    Z = torch.randn(100_000, 3, device=DEV)
    L = torch.randint(0, 4, (100_000,), device=DEV).float()
    check = _storage_check(server, monkeypatch)
    views = ("w", "z", "loss")

    progress = 0

    def step():
        nonlocal progress
        W[progress % W.shape[0]].add_(1e-3)
        progress += 1
        caliper.show(W, name="w")
        caliper.points(Z, L, name="z", classes=4)
        caliper.series(float(progress), name="loss")
        cadence(wait=False)

    def train(stopped):
        for _ in W:
            if stopped.is_set():
                return
            step()
        # Let the pump finish the last tick even if it remains open.
        with server.ring.immediate_publish():
            pass
        cadence()

    async def go():
        async with Client(server, max_queue=1) as c:
            step()
            for sub, view in enumerate(views, 1):
                await subscribe_and_join(server, c, monkeypatch, sub, view)
            received = {}
            changed = asyncio.Event()

            async def drain():
                while True:
                    msg = await c.recv()
                    if isinstance(msg, w.Snapshot):
                        received[msg.view] = msg.seq
                    elif isinstance(msg, w.Series):
                        received[msg.view] = float(msg.values.array()[-1])
                    changed.set()

            async def train_and_drain():
                previous = server.stats()["views"]
                await _training_pass(train)
                stats = server.stats()["views"]
                for name in ("w", "z"):
                    assert stats[name]["seq"] > previous[name]["seq"]
                expected = {"w": stats["w"]["seq"], "z": stats["z"]["seq"], "loss": progress}
                while received != expected:
                    changed.clear()
                    await changed.wait()
                assert server.stats()["series"]["loss"] == progress
                check("w", "z")

            async with asyncio.TaskGroup() as tasks:
                reader = tasks.create_task(drain())
                await train_and_drain()  # warm-up
                for passes in (1, 2):
                    for _ in range(passes):
                        await train_and_drain()
                reader.cancel()

    run(go())


# ---------------------------------------------------------------------------
# caliper.connect(): the producer's connection to a hub (a fake hub built from
# the codec; the real hub is tested at integration)
# ---------------------------------------------------------------------------
class FakeHub:
    """A hub that accepts producers: WELCOME with an assigned session id
    (the proposal plus "-hub" the first time, the proposal afterwards), then
    records what arrives; tests drive it through call()."""

    def __init__(self, token="hubtoken-0123456789abcdefghij", *, hold_welcome=False):
        self.token = token
        self.hellos, self.msgs, self.closes = [], [], []
        self.msg_connections = []
        self.closed_connections = set()
        self.ws = None
        self.loop = asyncio.new_event_loop()
        self.ready = Future()
        self.changed = asyncio.Event()
        self.welcome_allowed = asyncio.Event()
        if not hold_welcome:
            self.welcome_allowed.set()
        self.t = threading.Thread(target=self._run, daemon=True)
        self.t.start()
        self.ready.result()

    @property
    def url(self):
        return f"ws://127.0.0.1:{self.port}/v3/stream?token={self.token}"

    def _run(self):
        asyncio.set_event_loop(self.loop)
        try:
            self.loop.run_until_complete(self._start())
        except Exception as exc:
            self.ready.set_exception(exc)
        else:
            self.ready.set_result(None)
            self.loop.run_forever()
        finally:
            self.loop.close()

    async def _start(self):
        from websockets.asyncio.server import serve

        async def handler(ws):
            if ws.request.path != f"/v3/stream?token={self.token}":
                await ws.close(4000)
                return
            hello = w.decode(await ws.recv())
            self.hellos.append(hello)
            self.changed.set()
            connection = len(self.hellos)
            try:
                sid = hello.session["id"]
                if connection == 1:
                    sid += "-hub"
                await self.welcome_allowed.wait()
                await ws.send(w.encode(w.Welcome("hub", [], {"name": "fake-hub", "version": "0"},
                                                 dict(hello.session, id=sid))))
                self.ws = ws
                async for frame in ws:
                    m = w.decode(frame)
                    self.msgs.append(m)
                    self.msg_connections.append(connection)
                    self.changed.set()
                    if type(m) is w.Ping:
                        await ws.send(w.encode(w.Pong(m.nonce)))
            except ConnectionClosed:
                pass
            finally:
                self.closes.append(ws.close_code)
                self.closed_connections.add(connection)
                self.changed.set()

        self.server = await serve(handler, "127.0.0.1", 0, compression=None, max_size=None,
                                  open_timeout=None, close_timeout=None, ping_interval=None)
        self.port = self.server.sockets[0].getsockname()[1]

    def call(self, coro):
        return asyncio.run_coroutine_threadsafe(coro, self.loop).result()

    def send(self, msg):
        async def go():
            await self.ws.send(w.encode(msg))
        self.call(go())

    def drop(self, code=1011):
        async def go():
            await self.ws.close(code)
        self.call(go())

    def wait_hello(self):
        async def receive():
            while not self.hellos:
                self.changed.clear()
                await self.changed.wait()

        self.call(receive())

    def release_welcome(self):
        self.loop.call_soon_threadsafe(self.welcome_allowed.set)

    def wait_for(self, pred, pump=None, *, connection=None):
        async def receive():
            cursor = 0
            while True:
                for i, m in enumerate(self.msgs[cursor:], cursor):
                    if (connection is None or self.msg_connections[i] == connection) and pred(m):
                        return m
                assert connection not in self.closed_connections, (
                    f"hub connection {connection} closed before the expected message"
                )
                cursor = len(self.msgs)
                self.changed.clear()
                await self.changed.wait()

        if pump is None:
            return self.call(receive())

        async def go():
            pending = asyncio.run_coroutine_threadsafe(receive(), self.loop)
            return await _pump_until(asyncio.wrap_future(pending), pump)

        return run(go())

    def wait_closed(self):
        async def receive():
            while not self.closes:
                self.changed.clear()
                await self.changed.wait()

        self.call(receive())

    def close(self):
        async def go():
            self.welcome_allowed.set()
            self.server.close()
            await self.server.wait_closed()
        try:
            self.call(go())
        finally:
            self.loop.call_soon_threadsafe(self.loop.stop)
            self.t.join()


needs_native = pytest.mark.skipif(not NATIVE, reason="caliper.connect() needs caliper._netio")


@pytest.fixture
def hub(monkeypatch):
    monkeypatch.setenv("CALIPER_SESSION", "0")
    monkeypatch.setenv("CALIPER_NETIO", "1")
    h = FakeHub()
    yield h
    caliper.close()
    h.close()


@needs_native
def test_connect_streams_to_a_hub(hub):
    conn = caliper.connect(hub.url)
    hub.wait_for(lambda m: isinstance(m, w.Views))
    assert conn.connected
    (hello,) = hub.hellos
    assert hello.role == "producer" and hello.session["pid"] == os.getpid()
    assert conn.session == hello.session["id"] + "-hub"              # the hub's assignment
    W = torch.randn(300, 200, device=DEV)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731
    views = hub.wait_for(lambda m: isinstance(m, w.Views) and any(v["name"] == "w" for v in m.views),
                         pump=show)
    assert views.session == conn.session
    hub.send(w.Subscribe(7, "w", 70))
    reply = hub.wait_for(lambda m: isinstance(m, w.ViewReply) and m.request_id == 70, pump=show)
    assert reply.data_view["budget"]["max_extent"] == 512
    snap = hub.wait_for(lambda m: isinstance(m, w.Snapshot) and m.sub == 7, pump=show)
    assert snap.data.array().shape == (300, 200)
    assert np.allclose(snap.data.array(), W.cpu().numpy())
    for i in range(100):
        caliper.series(float(i), name="loss")
    hub.wait_for(lambda m: isinstance(m, w.Views) and any(v["name"] == "loss" for v in m.views))
    hub.send(w.Subscribe(8, "loss", 80))
    hub.wait_for(lambda m: isinstance(m, w.Series) and m.sub == 8
                 and m.start + len(m.values.array()) >= 100)
    vals = [x for m in hub.msgs if isinstance(m, w.Series) and m.sub == 8
            for x in m.values.array().tolist()]
    assert vals == [float(i) for i in range(100)]                   # the backfill
    s = _net.current_server() or _net._producer
    delivered = threading.Event()
    s.on_event(lambda ev: delivered.set())
    hub.send(w.Event("w", "pick", {"row": 3, "col": 4}, sub=7))
    delivered.wait()
    assert [e["detail"] for e in s.events()] == [{"row": 3, "col": 4}]
    assert caliper._server is None                                  # nothing listens for viewers


@needs_native
def test_connect_reconnects_and_resumes(hub, monkeypatch):
    conn = caliper.connect(hub.url)
    hub.wait_for(lambda m: isinstance(m, w.Views))
    assert conn.connected
    assigned = conn.session
    closed = threading.Event()
    closed_connections = []
    on_control = conn._p._on_control

    def record_close(kind, conn_id, frame):
        on_control(kind, conn_id, frame)
        if kind == "closed":
            closed_connections.append(conn_id)
            if len(closed_connections) == 2:
                closed.set()

    monkeypatch.setattr(conn._p, "_on_control", record_close)
    hub.drop()
    hub.wait_for(lambda m: isinstance(m, w.Views), connection=2)
    assert len(hub.hellos) == 2
    assert hub.hellos[1].session["id"] == assigned                  # proposes the assigned id
    assert conn.connected and conn.stats()["connects"] == 2
    hub.send(w.Bye(w.BYE_REPLACED, "another connection of this session"))
    closed.wait()
    assert conn.state == "replaced"
    # The client's loop sets "replaced" in the iteration that ends it, so no later
    # attempt follows, whatever the back-off: the attempt count stays.
    assert conn.stats()["attempts"] == 2 and len(hub.hellos) == 2


@needs_native
@pytest.mark.parametrize("listener", [False, True])
def test_hub_replacement_releases_pause_only_without_listener(hub, monkeypatch, listener):
    from caliper import _controls

    controls = _controls.Controls()
    monkeypatch.setattr(_controls, "CONTROLS", controls)
    monkeypatch.setattr(caliper, "_CTL", controls)
    connection = caliper.connect(hub.url)
    hub.wait_for(lambda message: isinstance(message, w.Views))
    server = caliper.serve(port=0) if listener else None

    announced = threading.Event()
    publish = controls._publish

    def record_publish(after_data=False):
        publish(after_data)
        if after_data:
            announced.set()

    monkeypatch.setattr(controls, "_publish", record_publish)
    controls.step()
    assert controls.pause()
    with ThreadPoolExecutor(max_workers=1) as executor:
        checkpoint = executor.submit(controls.step)
        try:
            announced.wait()
            assert not checkpoint.done()
            hub.send(w.Bye(w.BYE_REPLACED, "another connection of this session"))
            hub.wait_closed()
            if server is not None:
                with RawViewer(server) as viewer:
                    viewer.send(w.Hello("viewer", [w.CAP_CONTROLS], {"name": "test", "version": "0"}))
                    state = viewer.expect(lambda message: isinstance(message, w.Controls), "run controls")
                    assert state.run["state"] == w.RUN_PAUSED
                    viewer.send(w.Control(1, w.OP_RESUME))
                    result = viewer.expect(lambda message: isinstance(message, w.ControlReply), "resume reply")
                    assert result.request_id == 1 and result.status == w.STATUS_OK
            checkpoint.result()
            assert connection.state == "replaced"
            assert controls.state == w.RUN_RUNNING
        finally:
            controls._release()


@needs_native
def test_connect_never_blocks_training(monkeypatch):
    monkeypatch.setenv("CALIPER_SESSION", "0")
    monkeypatch.setenv("CALIPER_NETIO", "1")
    W = torch.randn(64, 64, device=DEV)

    def training_calls():
        with caliper.LOCK:
            caliper.show(W, name="w")
            caliper.series(1.0, name="s")

    # Reserve a loopback port without a listener. Keep it unavailable throughout
    # both attempts, even if other tests bind ports on this host.
    with socket.socket() as unavailable:
        unavailable.bind(("127.0.0.1", 0))
        port = unavailable.getsockname()[1]
        try:
            conn = caliper.connect(f"ws://127.0.0.1:{port}/v3/stream?token=" + "x" * 32)
            while conn.stats()["attempts"] == 0:
                assert not conn.connected
            training_calls()
            completed = conn.stats()["attempts"]
            while True:
                state = conn.stats()
                assert state["state"] in ("connecting", "waiting") and not state["connected"]
                if state["attempts"] > completed:
                    break
        finally:
            caliper.close()

    hub = FakeHub()
    make_sender = _netio.Server

    async def connect_after_training():
        release = asyncio.Event()

        async def start(connect_upstream, url, identity):
            await release.wait()
            # Use the same lock as the normal caliper.connect call.
            with caliper.LOCK:
                connect_upstream(url, identity)

        class HeldSender:
            def __init__(self, *args, **kwargs):
                self.native = make_sender(*args, **kwargs)

            def __getattr__(self, name):
                return getattr(self.native, name)

            def connect_upstream(self, url, identity):
                tasks.create_task(start(self.native.connect_upstream, url, identity))

        async with asyncio.TaskGroup() as tasks:
            try:
                # Hold the start before the native handshake can run its clock.
                with monkeypatch.context() as hooks:
                    hooks.setattr(_netio, "Server", HeldSender)
                    conn = caliper.connect(hub.url)
                await asyncio.to_thread(training_calls)
                state = conn.stats()
                assert state["attempts"] == 0 and not state["connected"]
            finally:
                release.set()
        return conn

    try:
        conn = run(connect_after_training())
        hub.wait_for(lambda m: isinstance(m, w.Views), connection=1)
        assert conn.connected and conn.stats()["attempts"] == 1
    finally:
        try:
            caliper.close()
        finally:
            hub.close()


@needs_native
def test_connect_finds_the_hub(hub, monkeypatch, tmp_path):
    f = tmp_path / "hub.json"
    f.write_text(json.dumps({"pid": 1, "port": hub.port, "token": hub.token, "version": 1,
                             "stream_url": f"ws://127.0.0.1:{hub.port}/v3/stream",
                             "url": f"http://127.0.0.1:{hub.port}/?token={hub.token}"}))
    monkeypatch.setenv("CALIPER_HUB_FILE", str(f))
    monkeypatch.delenv("CALIPER_HUB_URL", raising=False)
    assert _net.hub_file() == str(f)
    assert _net.hub_stream_url() == hub.url
    monkeypatch.setenv("CALIPER_HUB_URL", f"http://localhost:{hub.port}/?token=abcdefghijklmnopqrstuvwx")
    assert _net.hub_stream_url() == f"ws://127.0.0.1:{hub.port}/v3/stream?token=abcdefghijklmnopqrstuvwx"
    assert _net.hub_stream_url(hub.url) == hub.url
    monkeypatch.delenv("CALIPER_HUB_URL")
    conn = caliper.connect()                                        # through the hub file
    hub.wait_for(lambda m: isinstance(m, w.Views))
    assert conn.connected
    monkeypatch.setenv("CALIPER_HUB_FILE", str(tmp_path / "missing.json"))
    with pytest.raises(RuntimeError, match="no file exists at the path of the hub file"):
        _net.hub_stream_url()
    with pytest.raises(ValueError):
        _net.hub_stream_url("ws://example.com:7340/v3/stream?token=abc")


@needs_native
def test_hub_abort_keeps_the_local_listener(hub):
    server = caliper.serve()
    conn = caliper.connect(hub.url)
    hub.wait_for(lambda msg: isinstance(msg, w.Views))
    conn.abort()
    hub.wait_closed()
    assert not conn.connected
    with RawViewer(server) as viewer:
        viewer.send(w.Hello("viewer"))
        viewer.expect(lambda msg: isinstance(msg, w.Views), "the listener still accepts viewers")


@needs_native
def test_serve_and_connect_share_one_producer(hub, monkeypatch):
    conn = caliper.connect(hub.url)
    check_scope = records.preserve_scope(_net, monkeypatch)
    server = caliper.serve()                                        # starts listening on the same producer
    hub.wait_for(lambda m: isinstance(m, w.Views))
    assert conn.connected and server is _net._producer
    check_scope(server)
    W = torch.randn(64, 64, device=DEV)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731
    hub.wait_for(lambda m: isinstance(m, w.Views) and any(v["name"] == "w" for v in m.views), pump=show)
    hub.send(w.Subscribe(1, "w", 1))

    async def go():
        async with Client(server) as c:
            await c.subscribe(2, "w", pump=show)
            return await c.expect(w.Snapshot, pump=show)
    local = run(go())
    remote = hub.wait_for(lambda m: isinstance(m, w.Snapshot), pump=show)
    assert local.data.array().shape == remote.data.array().shape == (64, 64)
    assert server.stats()["views"]["w"]["groups"] == 1               # computed once for both
    caliper.close()
    hub.wait_closed()
    assert w.CLOSE_NORMAL in hub.closes
    assert any(isinstance(m, w.Bye) and m.reason == w.BYE_NORMAL for m in hub.msgs)


# ---------------------------------------------------------------------------
# ticks: the views of a step share one event
# ---------------------------------------------------------------------------
async def subscribe_and_join(server, client, monkeypatch, sub_id, name, pump=None, **options):
    """The native sender can send VIEW_REPLY before the pump joins the group."""
    loop = asyncio.get_running_loop()
    joined = asyncio.Event()
    join = server.producer.join

    def record_join(link, sub):
        join(link, sub)
        if sub.sub == sub_id and sub.view == name:
            loop.call_soon_threadsafe(joined.set)

    with monkeypatch.context() as hooks:
        hooks.setattr(server.producer, "join", record_join)
        reply = await client.subscribe(sub_id, name, pump=pump, **options)
        assert reply.error is None
        await joined.wait()


@pytest.fixture
def cadence(server, monkeypatch):
    """Set the time of each call. The pump still publishes real CPU and MPS data."""
    from caliper import _net_native, _net_ring
    from test_ring import _Clock

    ring = server.ring
    published = threading.Condition(ring.lock)
    deliver = server.producer.deliver
    clock = _Clock()
    clock.now = time.perf_counter()

    failures = []
    delivering = False

    def publish(pending):
        nonlocal delivering
        with published:
            delivering = True
        try:
            deliver(pending)
        except Exception as exc:
            failures.append(exc)
            raise
        finally:
            with published:
                delivering = False
                published.notify_all()

    def advance(interval=None, *, wait=True):
        # Only a closed tick has given its stages to the pump.
        if wait and ring.tick is None:
            with published:
                while not failures and (delivering or any(
                    stage.busy for view in ring.views.values()
                    for group in view.groups.values() for stage in group.stages
                )):
                    published.wait()
                if failures:
                    raise failures[0]
        clock.now += ring.tick_interval if interval is None else interval

    with monkeypatch.context() as hooks:
        hooks.setattr(server.producer, "deliver", publish)
        for module in (caliper, _net, _net_ring, _net_native):
            hooks.setattr(module, "time", clock)
        yield advance


@pytest.mark.parametrize("device", DEVICES)
def test_views_share_one_tick(server, device, cadence):
    W = torch.randn(256, 256, device=device)
    Z = torch.randn(2000, 2, device=device)
    loss = torch.zeros((), device=device)
    import caliper._net_ring as R
    events = 0
    if device == "mps":
        real = torch.mps.Event

        class Counted(real):
            def record(self, *a, **k):
                nonlocal events
                events += 1
                return super().record(*a, **k)

    def step():
        W.add_(1e-3)
        cadence(server.ring.tick_interval / 2)
        caliper.show(W, name="w")
        caliper.series(loss + 1, name="loss")
        caliper.points(Z, name="z")

    async def go():
        async with Client(server) as c:
            for i, v in enumerate(("w", "z", "loss")):
                await c.subscribe(i + 1, v, pump=step)
            await c.expect(w.Snapshot, pump=step, pred=lambda m: m.view == "z")
            ring = server.ring
            n0, k0 = ring.counters["taken"], ring.counters["ticks"]
            if device == "mps":
                R._torch().mps.Event = Counted
            try:
                # Offer twice per tick. The second call must respect the same rate.
                for _ in range(2 * int(R.DEFAULT_RATE_HZ)):
                    step()
                if ring.tick is not None:
                    step()
            finally:
                if device == "mps":
                    R._torch().mps.Event = real
            taken, ticks = ring.counters["taken"] - n0, ring.counters["ticks"] - k0
            assert ring.tick is None                    # the last step's tick closed itself
            seq = server.stats()["views"]["w"]["seq"]
            got = await c.expect(w.Snapshot, pred=lambda m: m.view == "w" and m.seq == seq)
            return taken, ticks, got
    taken, ticks, got = run(go())
    # w and z share the ticks (a tick lacks one only when the pump has not yet
    # freed its staging buffers, which a loaded machine can cause), and a tick serves each of
    # the two snapshot views at most once.
    assert ticks >= 10 and ticks <= taken <= 2 * ticks
    # The logical second can include a tick open at the start and a final partial tick.
    assert ticks <= R.DEFAULT_RATE_HZ + 2
    if device == "mps":
        # The tick's close records its one event (the series rides in it), and nothing else in
        # the window records one: a tick that took nothing records none.
        assert events <= ticks


@pytest.mark.parametrize("device", DEVICES)
def test_slower_rates_hold_with_ticks(server, device, cadence):
    """A view called with rate=30 alone, and a subscription with max_rate 20
    beside a view at the session's rate, keep to their rates."""
    A = torch.randn(64, 64, device=device)
    B_ = torch.randn(64, 64, device=device)
    alone = [True]

    def step():
        cadence()
        caliper.show(A, name="a", rate=30)
        if not alone[0]:
            caliper.show(B_, name="b")

    def take(n):
        """Record the group times of n takes and the other view's sequence change."""
        ring = server.ring
        a0, b0 = ring.views["a"].seq, ring.views["b"].seq if "b" in ring.views else 0
        times, last = [], a0
        while len(times) < n:
            step()
            v = ring.views["a"]
            if v.seq != last:
                last = v.seq
                with ring.lock:
                    times.append(max(g.last for g in v.groups.values()))
        b = (ring.views["b"].seq if "b" in ring.views else 0) - b0
        return min(y - x for x, y in zip(times, times[1:])), b

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "a", pump=step)
            await c.expect(w.Snapshot, pump=step, pred=lambda m: m.view == "a")
            gap_30, _ = take(15)
            alone[0] = False
            await c.subscribe(2, "b", pump=step)
            await c.send(w.Unsubscribe(1))
            await c.subscribe(3, "a", pump=step, max_rate=20)
            await c.expect(w.Snapshot, pump=step, pred=lambda m: m.sub == 3)
            gap_20, b = take(10)
            return gap_30, gap_20, b
    gap_30, gap_20, b = run(go())
    print(f"\nshortest gaps on the ring's times: {gap_30 * 1e3:.2f} ms at rate=30, "
          f"{gap_20 * 1e3:.2f} ms at max_rate=20; b took {b}")
    # The due rule of the ring (caliper/_net_ring.py, _group_due) on the ring's own times: a group
    # takes its next snapshot once its interval has passed, less a slack. Alone, view a opens
    # each tick itself, which allows 1 ms. Beside b at the session's rate, a can join a tick that
    # b holds open, which allows half a tick.
    assert gap_30 >= 1 / 30 - 0.001, gap_30
    assert gap_20 >= 1 / 20 - server.ring.tick_interval / 2, gap_20
    # b at the session's rate takes more snapshots than a at 20 a second meanwhile
    assert b >= 2 * 9, b


@pytest.mark.parametrize("device", DEVICES)
def test_late_view_resumes_after_a_pause(server, device, cadence):
    """A view called after the step's tick has closed is served again after
    the calls pause for longer than a second (an evaluation, say)."""
    A = torch.randn(64, 64, device=device)
    Z = torch.randn(500, 2, device=device)

    def step():
        cadence()
        caliper.show(A, name="first")
        caliper.points(Z, name="late")

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "first", pump=step)
            await c.subscribe(2, "late", pump=step)
            await c.expect(w.Snapshot, pump=step, pred=lambda m: m.sub == 2)
            ring = server.ring
            import caliper._net_ring as R
            # no view calls until the ring no longer counts the views as called lately
            cadence(R.OFFER_REFRESH_S + ring.tick_interval)
            n0, k0 = ring.views["late"].seq, ring.counters["ticks"]
            while ring.counters["ticks"] - k0 < 30:
                step()
            return ring.views["late"].seq - n0, ring.counters["ticks"] - k0
    late, ticks = run(go())
    assert late >= ticks - 2, (late, ticks)          # the late view is in every tick but the first


@pytest.mark.parametrize("device", DEVICES)
def test_calls_spread_in_a_step_share_a_tick(server, device, cadence, monkeypatch):
    """View calls made far apart in one step (longer than a tick), with a
    series call between them, still share that step's tick."""
    W = torch.randn(64, 64, device=device)
    Z = torch.randn(500, 2, device=device)
    loss = torch.zeros((), device=device)

    def step():
        cadence()
        caliper.show(W, name="w")
        tick = server.ring.tick
        cadence(2 * server.ring.tick_interval)           # more than one tick
        caliper.series(loss + 1, name="loss")
        cadence()
        caliper.points(Z, name="z")
        return tick

    async def go():
        async with Client(server) as c:
            # A subscription in the middle of a step can join z to the next w.
            # Offer all three views first. Start the next step after all joins.
            step()
            for i, v in enumerate(("w", "z", "loss")):
                await subscribe_and_join(server, c, monkeypatch, i + 1, v)
            step()
            await c.expect(w.Snapshot, pred=lambda m: m.view == "z")
            await c.expect(w.Series, pred=lambda m: m.sub == 3)
            ring = server.ring
            n0, k0 = ring.counters["taken"], ring.counters["ticks"]
            for _ in range(30):
                tick = step()
                assert tick is not None and ring.tick is None
                assert [p.view for p in tick.pending] == ["w", "z"]
                assert ring.series["loss"] in tick.served
            return ring.counters["taken"] - n0, ring.counters["ticks"] - k0
    taken, ticks = run(go())
    # a tick serves each of the two snapshot views at most once
    assert ticks >= 10 and ticks <= taken <= 2 * ticks, (taken, ticks)


@pytest.mark.parametrize("device", DEVICES)
def test_view_subscribed_while_a_series_ticks_alone(server, device, cadence, monkeypatch):
    """A view not called for a while is subscribed while a watched series, called
    first in each step, opens and closes ticks on its own; the view is then
    served from its next steps on. Each step is longer than a tick, so every
    series call opens one: a view called after the series used to be shut out
    of the ring by those ticks for good."""
    H = torch.randn(32, 32, device=device)
    loss = torch.zeros((), device=device)

    def series_only():
        cadence()
        caliper.series(loss + 1, name="loss")

    def step():
        series_only()
        caliper.show(H, name="h")

    async def go():
        async with Client(server) as c:
            step()                                       # both views exist
            await c.subscribe(1, "loss", pump=series_only)
            import caliper._net_ring as R
            ring = server.ring
            # h is not called until the ring no longer counts it as called lately
            cadence(R.OFFER_REFRESH_S + ring.tick_interval)
            series_only()
            await subscribe_and_join(server, c, monkeypatch, 2, "h", pump=series_only)
            n0 = server.ring.views["h"].seq
            for _ in range(15):
                step()
            return server.ring.views["h"].seq - n0
    served = run(go())
    assert served >= 10, served


# ---------------------------------------------------------------------------
# a viewer that sends and never reads
# ---------------------------------------------------------------------------
async def _overflow_with_sessions_held(server, show, attach, ping, monkeypatch):
    """Keep the writer in its first send after WELCOME while the reader fills the queue."""
    from websockets.asyncio.server import ServerConnection

    blocked = Future()
    release = Future()
    retired = Future()
    peak = 0
    send = ServerConnection.send

    with monkeypatch.context() as hooks:
        async def hold_sessions(ws, message, *args, **kwargs):
            if (ws in server._listener.conns and isinstance(message, bytes)
                    and w.decode_frame(message).type == w.MsgType.SESSIONS
                    and not blocked.done() and blocked.set_running_or_notify_cancel()):
                try:
                    link, = server.producer.links
                    handle = link.handle
                    close = link.close

                    def measure(frame):
                        nonlocal peak
                        peak = max(peak, len(link.control))
                        handle(frame)
                        peak = max(peak, len(link.control))

                    def record_close():
                        try:
                            close()
                        except BaseException as exc:
                            retired.set_exception(exc)
                            raise
                        retired.set_result(None)

                    hooks.setattr(link, "handle", measure)
                    hooks.setattr(link, "close", record_close)
                except BaseException as exc:
                    blocked.set_exception(exc)
                    raise
                blocked.set_result(None)
                await asyncio.shield(asyncio.wrap_future(release))
            return await send(ws, message, *args, **kwargs)

        hooks.setattr(ServerConnection, "send", hold_sessions)
        async with connect(server.stream_url, max_size=None, compression=None, ping_interval=None,
                           open_timeout=None, close_timeout=None, max_queue=1) as ws:
            writer = asyncio.wrap_future(blocked)
            try:
                await ws.send(w.encode(w.Hello("viewer", software={"name": "flood", "version": "0"})))
                assert isinstance(w.decode(await ws.recv()), w.Welcome)
                peer = asyncio.create_task(ws.recv())
                try:
                    done, _ = await asyncio.wait({writer, peer}, return_when=asyncio.FIRST_COMPLETED)
                    if writer in done:
                        writer.result()
                    if peer in done:
                        peer.result()
                        pytest.fail("The viewer received a frame before the SESSIONS hold.")
                finally:
                    peer.cancel()
                    await asyncio.gather(peer, return_exceptions=True)

                await ws.send(ping)
                with pytest.raises(ConnectionClosed) as ended:
                    while True:
                        show()
                        # send() can complete inline. Give the viewer loop a turn
                        # to process the close frame even without backpressure.
                        await asyncio.create_task(ws.send(attach))
                assert ended.value.rcvd is not None and ended.value.rcvd.code == _net.CLOSE_OVERFLOW, ended.value
            finally:
                blocked.cancel()
                release.set_result(None)
                ws.transport.abort()
                await ws.wait_closed()
                await asyncio.gather(writer, return_exceptions=True)
                if not blocked.cancelled() and blocked.exception() is None:
                    await asyncio.wrap_future(retired)

    stats = server.stats()
    return peak, stats["producer"].get("overflow_closed", 0), len(stats["connections"])


def test_control_queue_is_bounded_for_a_peer_that_never_reads(no_heartbeat, server, mode, monkeypatch, request):
    """A viewer sends requests for an unknown session and PINGs. It reads no
    application data during the flood. The server closes with code 1008 at the
    queue cap, and training calls keep returning. In the native mode the server
    fills the queue first, and a request of the viewer passes the cap."""
    limit = _net.MAX_CONTROL_FRAMES
    W = torch.randn(64, 64)
    attach = w.encode(w.Attach("no-such-session"))
    ping = w.encode(w.Ping(7))

    async def go():
        viewer = Client(server, max_queue=1)
        retired = Future()
        peak = 0
        held = False
        welcomed = False
        peer_close = None
        close = _net.Link.close

        def show():
            return caliper.show(W, name="w", rate=0)

        def record_close(link):
            if link.p is not server.producer:
                return close(link)
            try:
                close(link)
            except BaseException as exc:
                retired.set_exception(exc)
                raise
            retired.set_result(None)

        def pending():
            nonlocal peak
            stats = server.stats()
            connections = stats["connections"]
            peak = max(peak, max((c["control_frames"] for c in connections), default=0))
            return bool(connections) and not retired.done() and not stats["producer"].get("overflow_closed", 0)

        def fill():
            """Queue control frames up to the last place. The replies to the requests of a flood
            alone can need longer than the socket permits for a blocked write (write_timeout_ms in
            src/protocol/net/ws.h), and then that limit ends the link in place of the cap."""
            pong = w.encode(w.Pong(0))
            while True:
                conn, = server.stats()["connections"]
                room = limit - conn["control_frames"]
                if room <= 0:
                    return
                for _ in range(room):
                    assert server.nio.send(conn["id"], pong)

        async def flood():
            await viewer.ws.send(ping)
            while True:
                caliper.show(W, name="w")
                # Give the queue observer a turn even when send completes without a drain.
                await asyncio.create_task(viewer.ws.send(attach))

        with monkeypatch.context() as hooks:
            hooks.setattr(_net.Link, "close", record_close)
            async with connect(viewer.url, max_size=None, compression=None, ping_interval=None,
                               open_timeout=None, close_timeout=None, max_queue=viewer.max_queue) as ws:
                viewer.ws = ws
                try:
                    await ws.send(w.encode(w.Hello("viewer", software={"name": "flood", "version": "0"})))
                    viewer.welcome = await viewer.expect(w.Welcome)
                    welcomed = True
                    await confirm_attachment(viewer)
                    reply = await viewer.subscribe(1, "w", pump=show)
                    assert reply.error is None, reply.error
                    await viewer.expect(w.Snapshot, pump=show)

                    ws.transport.pause_reading()
                    try:
                        while pending():
                            show()
                            try:
                                held = await _write_blocked(server)
                            except (AssertionError, ValueError):
                                if server.stats()["connections"]:
                                    raise
                                break
                            if held:
                                break
                        if held and pending():
                            await asyncio.to_thread(fill)
                            sending = asyncio.create_task(flood())
                            try:
                                while not sending.done() and pending():
                                    # Observe native pump rounds even if the client send waits.
                                    await asyncio.to_thread(server.nio.listen, server.port)
                                if sending.done():
                                    sending.result()
                            finally:
                                sending.cancel()
                                await asyncio.gather(sending, return_exceptions=True)
                    finally:
                        ws.transport.resume_reading()

                    while True:
                        await ws.recv()
                except ConnectionClosed as exc:
                    peer_close = exc
                finally:
                    if peer_close is None:
                        ws.transport.abort()
                    await ws.wait_closed()
                    # An early close may follow native ownership without a delivered WELCOME.
                    if welcomed or server.counters.get("connections", 0):
                        await asyncio.wrap_future(retired)

        stats = server.stats()
        n = stats["producer"].get("overflow_closed", 0)
        left = len(stats["connections"])
        received = peer_close.rcvd if peer_close is not None else None
        outcome = (f"peer close {received.code}: {received.reason}" if received
                   else f"socket close {viewer.ws.close_code}, peer close cause unknown")
        request.node.add_report_section(
            "call", "Native queue outcome",
            f"Retained control observed: {held}. Peak: {peak}. Overflows: {n}. Links left: {left}. {outcome}.")
        if n and not held:
            pytest.fail("The native link reached the cap before backpressure was observed.")
        if n and received and received.code != _net.CLOSE_OVERFLOW:
            pytest.fail(f"The native link reached the cap and reported a different close: {outcome}")
        return peak, n, left

    if mode == "python":
        peak, n, left = run(_overflow_with_sessions_held(
            server, lambda: caliper.show(W, name="w"), attach, ping, monkeypatch))
    else:
        peak, n, left = run(go())
    assert n == 1 and left == 0
    assert peak <= limit
    assert caliper.show(W, name="w") is False         # still returns at once, nothing attached


@pytest.mark.parametrize("attached", [False, True])
def test_fatal_close_reads_the_answer_behind_queued_messages(server, attached):
    """The peer answers the close behind more messages than the input queue of
    a connection holds. The server drops them, thus it sees the answer."""
    async def go():
        async with connect(server.stream_url, max_size=None, compression=None, ping_interval=None,
                           open_timeout=None, close_timeout=None) as ws:
            if attached:
                await ws.send(w.encode(w.Hello("viewer")))
                while not isinstance(w.decode(await ws.recv()), w.Views):
                    pass
            # One write, so that all messages are there when the server closes.
            ws.protocol.send_text(b"not a Caliper Net message")
            for nonce in range(64):
                ws.protocol.send_binary(w.encode(w.Ping(nonce)))
            ws.send_data()
            with pytest.raises(ConnectionClosed) as end:
                while True:
                    await ws.recv()
            assert end.value.rcvd.code == w.CLOSE_UNSUPPORTED_DATA

    run(go())


@pytest.mark.parametrize("mode", ["python"], indirect=True)
def test_write_interval_ends_a_peer_that_stops_reading(server, viewer_closed, monkeypatch):
    """test_net_ws_posix.cpp has the case of the native sender."""
    monkeypatch.setattr(_net, "WS_WRITE_TIMEOUT_MS", 50)
    blocked = []
    drop = _net._Listener._drop

    def record_drop(listener, ws, cause):
        blocked.append(ws.transport.get_write_buffer_size())
        drop(listener, ws, cause)

    monkeypatch.setattr(_net._Listener, "_drop", record_drop)
    big = torch.randn(2048, 2048, device=DEV)
    with RawViewer(server) as viewer:
        viewer.send(w.Hello("viewer"))
        viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached stream list")
        caliper.show(big, name="big", rate=0)  # The first call registers the offer.
        viewer.expect(lambda m: isinstance(m, w.Views) and any(
            v["name"] == "big" and v["sources"] for v in m.views), "the offer")
        viewer.send(w.Subscribe(1, "big", 1, max_rate=240.0, data_view={"budget": {"max_extent": 2048}}))
        # The viewer reads nothing more. One frame is larger than the socket buffers.
        viewer.expect(lambda m: isinstance(m, w.ViewReply) and m.sub == 1, "the subscription")
        caliper.show(big, name="big", rate=0)
        viewer_closed.wait()
    assert len(blocked) == 1 and blocked[0] > 0
    assert not server.stats()["connections"]
    end = server.stats()["last_close"]
    assert end.pop("unsent_bytes") >= blocked[0]
    assert end == {"id": end["id"], "code": 1006, "reason": "the peer stopped reading the socket output",
                   "initiated_here": False, "delivery": "lost"}


@pytest.mark.parametrize("mode", ["python"], indirect=True)
def test_write_interval_ends_a_close_that_the_peer_blocks(server, monkeypatch):
    """The close keeps its reason and reports the loss, without an abort."""
    big = torch.randn(2048, 2048, device=DEV)
    show = lambda: caliper.show(big, name="big", rate=0)  # noqa: E731

    async def go():
        async with Client(server, max_queue=1) as c:
            await c.subscribe(1, "big", {"budget": {"max_extent": 2048}}, max_rate=240, pump=show)
            await c.expect(w.Snapshot, pump=show)
            c.ws.transport.pause_reading()
            try:
                await _wait_for_stall(server, show, replacements=1)
                ended = asyncio.create_task(asyncio.to_thread(server.close))
                await asyncio.to_thread(server._ending.wait)
                # The watch of the connection waits for its first interval. A
                # second watch with a short interval starts after the request.
                monkeypatch.setattr(_net, "WS_WRITE_TIMEOUT_MS", 50)
                listener = server._listener
                ws, = listener.conns
                watch = asyncio.run_coroutine_threadsafe(listener._watch_writes(ws), server._loop)
                await asyncio.wrap_future(watch)
                await ended
            finally:
                c.ws.transport.abort()

    run(go())
    end = server.stats()["last_close"]
    assert end.pop("unsent_bytes") > 0
    assert end == {"id": end["id"], "requested_code": 1000, "requested_reason": "normal", "code": 1006,
                   "reason": "the peer stopped reading the socket output", "initiated_here": True,
                   "delivery": "lost"}


def test_close_interval_ends_a_peer_that_never_answers(server, monkeypatch):
    """The peer reads nothing until the server ended the socket. It still finds
    BYE and the close frame. The native sender waits for its close interval."""
    monkeypatch.setattr(_net, "WS_CLOSE_TIMEOUT_MS", 1)
    with RawViewer(server) as viewer:
        viewer.send(w.Hello("viewer"))
        viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached stream list")
        server.close()
        end = server.stats()["last_close"]
        assert end == {"id": end["id"], "requested_code": 1000, "requested_reason": "normal", "code": 1006,
                       "reason": "the peer did not complete the close", "initiated_here": True,
                       "delivery": "sent", "unsent_bytes": 0}
        assert viewer.expect(lambda m: isinstance(m, w.Bye), "BYE").reason == w.BYE_NORMAL
        assert viewer.next() is None and viewer.close_code == w.CLOSE_NORMAL
        assert viewer.s.recv(1) == b""       # the end of the stream and no reset


# The record of each end with no loss, without its connection number. Both senders give the same one.
NO_CLOSE_FRAME = "the peer closed the connection without a close frame"
ENDS = {
    "completed": {"requested_code": 1000, "requested_reason": "normal", "code": 1001, "reason": "answer",
                  "initiated_here": True, "delivery": "sent", "unsent_bytes": 0},
    "peer": {"code": 1001, "reason": "the page closed", "initiated_here": False, "delivery": "sent",
             "unsent_bytes": 0},
    "lost": {"code": 1006, "reason": NO_CLOSE_FRAME, "initiated_here": False, "delivery": "lost",
             "unsent_bytes": 0},
    "reset": {"code": 1006, "reason": os.strerror(errno.ECONNRESET), "initiated_here": False,
              "delivery": "lost", "unsent_bytes": 0},
    "pong": {"requested_code": 4004, "requested_reason": "The peer did not answer the ping.", "code": 1006,
             "reason": NO_CLOSE_FRAME, "initiated_here": True, "delivery": "sent", "unsent_bytes": 0},
    "abort": {"requested_code": 1001, "requested_reason": "shutdown", "code": 1006,
              "reason": "the close did not wait for the peer", "initiated_here": True, "delivery": "sent",
              "unsent_bytes": 0},
}


@pytest.mark.parametrize("end", ENDS)
def test_last_close_has_one_record_for_each_end(mode, end, monkeypatch, request):
    if end == "pong":
        monkeypatch.setattr(w, "PING_INTERVAL_MS", 50)
        monkeypatch.setattr(w, "PONG_TIMEOUT_MS", 50)
    server = request.getfixturevalue("server")
    viewer_closed = request.getfixturevalue("viewer_closed")

    class Viewer(RawViewer):
        _decode = staticmethod(w.decode) if end == "pong" else RawViewer._decode     # no PONG

    with Viewer(server) as viewer:
        viewer.send(w.Hello("viewer"))
        viewer.expect(lambda m: isinstance(m, w.Welcome), "WELCOME")
        if end != "pong":
            viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached stream list")
            viewer.send(w.Ping(7))
            viewer.expect(lambda m: isinstance(m, w.Pong), "PONG")       # the server has no output left
        if end == "completed":
            closing = threading.Thread(target=server.close)
            closing.start()
            while viewer.next() is not None:
                pass
            viewer.send_close(1001, "answer")
            closing.join()
        elif end == "peer":
            viewer.send_close(1001, "the page closed")       # and keep the TCP connection
        elif end == "lost":
            viewer.s.shutdown(socket.SHUT_WR)
        elif end == "reset":
            viewer.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            viewer.s.close()
        elif end == "pong":
            while viewer.next() is not None:
                pass
            viewer.s.shutdown(socket.SHUT_WR)                # the peer ends TCP and sends no close frame
        else:
            server.abort()
        viewer_closed.wait()
        record = server.stats()["last_close"]
    assert record == {"id": record["id"], **ENDS[end]}


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
@pytest.mark.parametrize("mode", ["python"], indirect=True)
def test_both_senders_give_the_same_fields_of_a_close(mode, monkeypatch):
    fields = []
    for native in "0", "1":
        monkeypatch.setenv("CALIPER_NETIO", native)
        with caliper.serve(port=0) as server, RawViewer(server) as viewer:
            viewer.send(w.Hello("viewer"))
            viewer.expect(lambda m: isinstance(m, w.Welcome), "WELCOME")
            server.abort()
            fields.append(set(server.stats()["last_close"]))
    assert fields[0] == fields[1]


def test_no_call_reaches_the_ring_after_a_close_starts(server, monkeypatch):
    """Another thread can continue its training during a close. The sender sends
    what it had at the start of the close, thus new work cannot hold the end."""
    x = torch.zeros(4)
    caliper.series(x.mean(), name="loss")
    before = server.ring.series["loss"].accepted
    handed_over = server._handed_over
    held = threading.Event()
    trained = threading.Event()

    def hold(busy):
        held.set()
        trained.wait()
        return handed_over(busy)

    monkeypatch.setattr(server, "_handed_over", hold)
    closer = threading.Thread(target=server.close)
    closer.start()
    held.wait()                              # the pump saw the close and has not ended it
    routed = caliper._series_tap, server._route in caliper._routes
    caliper.series(x.mean(), name="loss")
    caliper.series(1.0, name="late")
    accepted = server.ring.series["loss"].accepted, "late" in server.ring.series
    trained.set()
    closer.join()
    assert routed == (None, False)
    assert accepted == (before, False)
    assert server.closed


def test_a_pump_pass_takes_only_the_series_values_that_it_found(server, monkeypatch):
    """Another thread can give a value for each one that the pump takes. A pass must
    still end, because the pump answers viewers and ends the server between two passes."""
    class Fed(collections.deque):
        taken = 0

        def popleft(self):
            item = super().popleft()
            self.taken += 1
            if self.taken < 100:             # a pass without an end stops here and fails below
                self.append(item)
            return item

    caliper.series(0.0, name="loss")
    st = server.ring.series["loss"]
    pump_series = server.producer._pump_series
    passes = []

    def counted(state):
        found, state.q.taken = len(state.q), 0
        result = pump_series(state)
        passes.append((found, state.q.taken))
        return result

    with server.ring.lock:
        st.q = Fed([(1.0, time.monotonic_ns(), w.STAMP_ABSENT, time.time_ns())])
        monkeypatch.setattr(server.producer, "_pump_series", counted)
    server.close()
    assert passes and all(taken == found for found, taken in passes), passes


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
@pytest.mark.parametrize("mode", ["native"], indirect=True)
def test_native_close_drains_two_frames_through_one_socket_slot(mode, monkeypatch):
    """The second accepted frame must wait for room before BYE."""
    # Each frame of 15 MiB must fit the smallest control queue, which has 16 MiB.
    data = np.zeros((1920, 2048), np.float32)
    dv = {"source": "s", "index": {}, "reduce": {}, "budget": {}}
    frames = [w.encode(w.Snapshot(1, "w", seq, seq, w.Kind.HEATMAP, dv, data)) for seq in (1, 2)]
    # Allow the largest WebSocket header and exactly one snapshot.
    monkeypatch.setenv("CALIPER_WS_QUEUE_BYTES", str(max(map(len, frames)) + 14))
    server = caliper.serve(port=0)

    async def go():
        async with Client(server) as viewer:
            conn, = server.stats()["connections"]
            viewer.ws.transport.pause_reading()
            try:
                for frame in frames:
                    assert server.nio.send(conn["id"], frame)
                    # A listen reply comes from the native event loop. Then the
                    # first frame is in the socket queue and leaves room here.
                    assert server.nio.listen(server.port) == server.port
                # The second frame stays in the control queue while the first blocks.
                assert server.nio.control_bytes(conn["id"]) == len(frames[1])
                closing = asyncio.create_task(asyncio.to_thread(caliper.close))
                await asyncio.to_thread(server._ending.wait)
            finally:
                viewer.ws.transport.resume_reading()
            assert [(await viewer.expect(w.Snapshot)).seq for _ in frames] == [1, 2]
            assert (await viewer.expect(w.Bye)).reason == w.BYE_NORMAL
            await viewer.ws.wait_closed()
            assert viewer.ws.close_code == 1000
            await closing

    try:
        run(go())
        result = server.stats()["last_close"]
        assert result["delivery"] == "sent" and result["unsent_bytes"] == 0
    finally:
        server.close()


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
@pytest.mark.parametrize("mode", ["native"], indirect=True)
def test_native_close_reports_the_cause_behind_blocked_output(server, monkeypatch):
    """A last socket error must preserve the server's first close reason."""
    closed = Future()
    on_control = server._on_control

    def record(kind, conn, frame):
        on_control(kind, conn, frame)
        if kind == "closed":
            closed.set_result(frame)

    monkeypatch.setattr(server, "_on_control", record)

    class SilentViewer(RawViewer):
        # Read the PING without the automatic PONG. Then leave the socket unread.
        _decode = staticmethod(w.decode)

    with SilentViewer(server) as viewer:
        viewer.send(w.Hello("viewer"))
        viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached stream list")
        viewer.expect(lambda m: type(m) is w.Ping, "PING")
        conn, = server.stats()["connections"]
        # The heatmap of 15 MiB fits the smallest control queue and fills the socket. A later control stays behind it.
        data = np.zeros((1920, 2048), np.float32)
        dv = {"source": "s", "index": {}, "reduce": {}, "budget": {}}
        snapshot = w.encode(w.Snapshot(1, "w", 1, 1, w.Kind.HEATMAP, dv, data))
        assert server.nio.send(conn["id"], snapshot)
        assert server.nio.send(conn["id"], w.encode(w.Pong(0)))
        assert server.nio.listen(server.port) == server.port
        assert server.stats()["connections"][0]["control_frames"]
        viewer.send(w.Attach("no-such-session"))
        reason = closed.result()
        assert server.stats()["producer"]["overflow_closed"] == 0
        assert b"The peer did not answer the ping." in reason
        result = json.loads(reason)
        assert result["requested_code"] == 4004
        assert result["requested_reason"] == "The peer did not answer the ping."
        assert result["delivery"] == "lost"
        assert result["unsent_bytes"] > 0
        assert result["code"] == 1006
        assert result["reason"] == "the peer stopped reading the socket output"
        assert server.stats()["last_close"] == {"id": conn["id"], **result}


def test_producer_state_broadcasts_coalesce_without_overflow(server, mode):
    """Rapid producer-originated state broadcasts (CONTROLS, SELECTION per space,
    unrequested PROGRAM_STATE, and VIEWS) coalesce in place for a stalled viewer
    without triggering overflow_closed (1008), while the viewer receives the
    latest state once it resumes reading."""
    big = torch.randn(512, 512)

    async def go():
        ws = await connect(server.stream_url, max_size=None, compression=None, ping_interval=None,
                           open_timeout=None, close_timeout=None, max_queue=1)
        c = Client(server)
        c.ws = ws
        await c.send(w.Hello(
            "viewer",
            capabilities=[w.CAP_CONTROLS, w.CAP_SELECTION, w.CAP_PROGRAMS],
            software={"name": "slow", "version": "0"},
        ))
        # Complete handshake and wait for initial attachment before calling show().
        await c.expect(w.Views, pred=lambda m: m.session is not None)
        show = lambda: caliper.show(big, name="big", rate=0)  # noqa: E731
        reply = await c.subscribe(1, "big", max_rate=240.0, pump=show)
        assert reply.error is None

        # Stop reading on `ws` and fill its transport buffer until snapshots supersede.
        await _wait_for_stall(server, show, replacements=3)
        conns = server.stats()["connections"]
        assert conns and conns[0].get("superseded", 0) >= 3, conns
        conn_id = conns[0]["id"]
        link = next(iter(server.producer.links))

        frames = []
        for i in range(1, 151):
            frames.append((
                i,
                w.encode_frame(w.MsgType.CONTROLS, {
                    "run": {"state": "running", "step": i},
                    "params": [],
                    "actions": [],
                }),
                w.encode_frame(w.MsgType.SELECTION, {
                    "space": "samples", "items": [i], "truncated": False,
                }),
                w.encode_frame(w.MsgType.SELECTION, {
                    "space": "step", "items": [1000 + i], "truncated": False,
                }),
                w.encode_frame(w.MsgType.PROGRAM_STATE, {
                    "programs": [], "step": i,
                }),
            ))

        # Burst 150 CONTROLS, 150 SELECTIONs on two spaces, 150 unrequested PROGRAM_STATEs,
        # and VIEWS updates while the viewer is stalled.
        if mode == "native":
            for i, ctl, sel_a, sel_b, ps in frames:
                assert server.nio.send(conn_id, ctl)
                assert server.nio.send(conn_id, sel_a)
                assert server.nio.send(conn_id, sel_b)
                assert server.nio.send(conn_id, ps)
                if i % 10 == 0:
                    server.nio.set_views("[]", "")
        else:
            done = threading.Event()
            err = []

            def burst_on_loop():
                try:
                    for i, ctl, sel_a, sel_b, ps in frames:
                        assert link.push(ctl)
                        assert link.push(sel_a)
                        assert link.push(sel_b)
                        assert link.push(ps)
                        if i % 10 == 0:
                            link.queue_views()
                except BaseException as exc:
                    err.append(exc)
                finally:
                    done.set()

            server._loop.call_soon_threadsafe(burst_on_loop)
            done.wait()
            if err:
                raise err[0]

        stalled_stats = server.stats()
        assert stalled_stats["producer"].get("overflow_closed", 0) == 0
        assert len(stalled_stats["connections"]) == 1
        assert stalled_stats["connections"][0]["control_frames"] <= 16

        # Resume reading: viewer must receive the latest coalesced state for every broadcast type.
        last_ctl_step = None
        last_sel = {}
        last_ps_step = None
        while True:
            m = await c.recv()
            if isinstance(m, w.Controls):
                last_ctl_step = m.run.get("step")
            elif isinstance(m, w.Selection):
                last_sel[m.space] = list(m.items)
            elif isinstance(m, w.ProgramState) and m.request_id is None:
                last_ps_step = m.step
            if (last_ctl_step == 150 and last_sel.get("samples") == [150]
                    and last_sel.get("step") == [1150] and last_ps_step == 150):
                break
        await c.close()
        return last_ctl_step, last_sel, last_ps_step, server.stats()["producer"].get("overflow_closed", 0)

    ctl_step, sel, ps_step, overflow = run(go())
    assert ctl_step == 150
    assert sel == {"samples": [150], "step": [1150]}
    assert ps_step == 150
    assert overflow == 0


def test_link_preserves_requested_program_state_replies_while_coalescing_broadcasts():
    """PROGRAM_STATE replies carrying request_id are queued individually, whereas
    unrequested PROGRAM_STATE broadcasts coalesce in place."""
    import collections
    dummy_producer = types.SimpleNamespace(
        counters=collections.Counter(),
        views_msg=lambda ln: w.Views([], None),
        controls=None,
    )
    ln = _net.Link(dummy_producer)
    ln.push(w.encode_frame(w.MsgType.PROGRAM_STATE, {"programs": [], "step": 1}))
    ln.push(w.encode_frame(w.MsgType.PROGRAM_STATE, {"programs": [], "step": 2}))
    ln.push(w.encode_frame(w.MsgType.PROGRAM_STATE, {"programs": [], "request_id": 11, "step": 3}))
    ln.push(w.encode_frame(w.MsgType.PROGRAM_STATE, {"programs": [], "request_id": 12, "step": 4}))
    ln.push(w.encode_frame(w.MsgType.PROGRAM_STATE, {"programs": [], "step": 5}))
    out = []
    while True:
        frame, _ = ln.next_frame(0.0)
        if frame is None:
            break
        out.append(w.decode(frame))
    assert len(out) == 3
    assert out[0].request_id is None and out[0].step == 5
    assert out[1].request_id == 11 and out[1].step == 3
    assert out[2].request_id == 12 and out[2].step == 4


# ---------------------------------------------------------------------------
# the frame limit
# ---------------------------------------------------------------------------
def test_largest_views_fit_one_frame():
    """What resolution accepts encodes in one frame with a long head: a heatmap
    at the largest payload accepted, points at LIMIT_MAX_POINTS with labels
    and a histogram at MAX_BINS; one cell more than the heatmap does not."""
    from caliper import _dataview as dv
    names = {"index": {"layer" * 12 + str(i): [0, 4096, 1] for i in range(6)}}  # metadata of some size
    rows = w.MAX_PAYLOAD_BYTES // 4 // 4096
    cases = [(w.Kind.HEATMAP, np.zeros((rows, 4096), np.float32), None),
             (w.Kind.POINTS, np.zeros((w.LIMIT_MAX_POINTS, 3), np.float32),
              np.zeros(w.LIMIT_MAX_POINTS, np.float32)),
             (w.Kind.HISTOGRAM, np.zeros(w.MAX_BINS, np.float32), None)]
    for kind, data, aux in cases:
        _, n = w.encode_parts(w.Snapshot(1, "v" * 63, 2**40, 2**60, kind, names, data, aux=aux,
                                         stats=[1e30] * w.MAX_STATS))
        assert n <= w.MAX_FRAME_BYTES, (kind, n)
    view = {"id": 1, "name": "w", "kind": 1, "default": {},
            "sources": [{"name": "data", "dtype": "f32",
                         "dims": [{"name": "row", "size": 4096}, {"name": "col", "size": 4096}]}]}
    with pytest.raises(dv.DataViewError, match="ask for a smaller max_extent, at most 4063 here"):
        dv.resolve(view, {"budget": {"max_extent": 4096}})
    assert dv.resolve(view, {"budget": {"max_extent": 4031}})["budget"]["max_extent"] == 4031


def test_a_view_too_large_for_a_frame_is_refused(server):
    """max_extent 4096 on a 4096 by 4096 weight is refused with bad_data_view,
    and the connection goes on: the same subscription with a smaller budget
    gets its snapshots."""
    W = torch.zeros(4096, 4096)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "w", {"budget": {"max_extent": 4096}}, pump=show)
            assert r.error is not None and r.error["code"] == w.ERR_BAD_DATA_VIEW, r.error
            assert "ask for a smaller max_extent, at most 4063 here" in r.error["message"]
            r = await c.subscribe(1, "w", {"budget": {"max_extent": 1024}}, pump=show)
            assert r.error is None
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1)
            return s.data.shape
    assert run(go()) == (1024, 1024)


def test_a_snapshot_over_the_frame_limit_is_not_sent(server, mode, monkeypatch):
    """A snapshot that cannot be encoded (only possible past resolution, so it
    is handed to the native sender directly here) is counted and dropped, not
    sent as an empty message, and the connection goes on."""
    if mode != "native":
        pytest.skip("the native sender's publish() is the path past resolution")
    W = torch.randn(32, 32)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731
    big = np.zeros(w.MAX_FRAME_BYTES // 4 + 1, np.float32)

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "w", pump=show)
            await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1)
            caliper.show(W, name="oversize", rate=0)
            joined = asyncio.Event()
            loop = asyncio.get_running_loop()
            join = server.producer.join

            def record_join(link, sub):
                join(link, sub)
                if sub.view == "oversize":
                    loop.call_soon_threadsafe(joined.set)

            with monkeypatch.context() as hooks:
                hooks.setattr(server.producer, "join", record_join)
                reply = await c.subscribe(2, "oversize")
                assert reply.error is None
                await joined.wait()
            v = server.ring.views["oversize"]
            gid = next(iter(v.groups.values())).__dict__["gid"]
            failed = server.stats()["producer"]["encode_failed"]
            server.nio.publish(gid, "oversize", 10_000, 0, int(w.Kind.HEATMAP), "[]", "", 0, 0,
                               0.0, 1.0, 0, 0,
                               0, -1, int(w.DType.F32), [big.size, 1], big.ctypes.data, big.nbytes, 0, 0,
                               "", False, 0, 0)
            # The native sender serves the least recently sent subscription first.
            # Sub 2 has never sent a frame, so it precedes a new snapshot from sub 1.
            seq = server.ring.views["w"].seq
            await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1 and m.seq > seq)
            assert server.stats()["producer"]["encode_failed"] == failed + 1
            assert not any(isinstance(m, w.Snapshot) and m.sub == 2 for m in c.inbox)
    run(go())


# ---------------------------------------------------------------------------
# the session token stays out of reprs, errors and logs
# ---------------------------------------------------------------------------
def test_the_token_is_not_in_a_repr_or_an_error(server):
    tok = server.token
    assert tok in server.url                          # serve() prints the link by design
    for text in (repr(server), str(server)):
        assert tok not in text and "token=..." in text and server._control_token not in text
    with pytest.raises(ValueError) as e:              # a link connect() cannot use
        caliper.connect(f"ftp://127.0.0.1:1/v3/stream?token={tok}")
    assert tok not in str(e.value)

    import logging
    import caliper._net_native as NN

    class Stub:                                       # a hub connection whose native error quotes the link
        def upstream(self):
            return {"state": "waiting", "connected": False, "session": "", "url": "",
                    "error": f"not a ws:// URL: wss://127.0.0.1:1/v3/stream?token={tok}", "attempts": 1,
                    "connects": 0}
    hub = NN.HubConnection(types.SimpleNamespace(nio=Stub(), identity={"id": "x"}),
                           f"ws://127.0.0.1:1/v3/stream?token={tok}")
    assert tok not in repr(hub) and tok not in str(hub.stats())

    seen = []

    class Keep(logging.Handler):
        def emit(self, record):
            seen.append(self.format(record))
    h = Keep()
    log = logging.getLogger("caliper.net")
    log.addHandler(h)
    old = log.level
    log.setLevel(logging.DEBUG)
    try:
        log.info("GET %s", f"/v3/stream?token={tok}")
        try:
            raise RuntimeError(f"rejected ws://127.0.0.1:1/v3/stream?token={tok}")
        except RuntimeError:
            log.debug("connection failed", exc_info=True)
    finally:
        log.removeHandler(h)
        log.setLevel(old)
    assert len(seen) == 2 and not any(tok in s for s in seen), seen


# ---------------------------------------------------------------------------
# the native sender's lifetime
# ---------------------------------------------------------------------------
@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
def test_native_close_from_two_threads_joins_once():
    """close() from two threads at once (the script's close() and caliper.close()
    at exit, say) joins the native threads once and returns in both."""
    from caliper import _netio
    for _ in range(20):
        nio = _netio.Server(0, "t" * 32, "c" * 32,
                            json.dumps({"id": "clp-1-aaaaaa", "script": "x", "pid": 1, "start_unix_ms": 1}),
                            "{}", [], 4, 4096, 10_000, 10_000, 30_000)
        barrier = threading.Barrier(3)
        done = []

        def close():
            barrier.wait()
            nio.close()
            done.append(1)
        ts = [threading.Thread(target=close) for _ in range(3)]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
        assert len(done) == 3 and not any(t.is_alive() for t in ts)
        del nio                                       # the destructor's close() after both


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
def test_native_listen_after_close_fails_at_once():
    """listen() on a closed native server raises instead of waiting for a loop
    that has exited."""
    from caliper import _netio
    nio = _netio.Server(-1, "t" * 32, "c" * 32,
                        json.dumps({"id": "clp-1-aaaaaa", "script": "x", "pid": 1, "start_unix_ms": 1}),
                        "{}", [], 4, 4096, 10_000, 10_000, 30_000)
    nio.close()
    out = []

    def listen():
        try:
            nio.listen(0)
            out.append("listened")
        except RuntimeError as e:
            out.append(str(e))
    t = threading.Thread(target=listen, daemon=True)
    t.start()
    t.join()
    assert out == ["listen: the server is closed"]


@pytest.mark.parametrize("native", [False, True])
def test_the_sender_time_of_a_pass_is_only_that_of_the_work_which_the_pass_gave(monkeypatch, request, native):
    # Each read of this thread clock is one second later than the last one, thus each item that
    # counts for the shared cadence adds one second to ring.publish_s.
    from caliper import _net_controls, _net_native, _net_scene, _scene
    from caliper._convert import plan_show
    clock = iter(range(1000))
    monkeypatch.setattr(time, "thread_time", lambda: next(clock))
    ring = _net._DeliveryRing(None, wake=lambda: None)
    request.addfinalizer(ring.close)        # else the shared cadence gates the passes of later tests for its views
    transport = _net.NetTransport()
    if native:
        nio = types.SimpleNamespace(
            _copy_snapshot=lambda *a: object(), _publish_snapshot=lambda *a: True, series_append=lambda *a: None,
            series_drop=lambda *a: None, set_views=lambda *a: None, sub_open=lambda *a: True,
            queued=lambda conn: 0, send=lambda *a: True)
        producer = _net_native._NativeProducer(ring, {"id": "test-session"}, transport, nio)
        link = _net_native._NativeLink(producer, 1)
    else:
        producer = _net._Producer(ring, {"id": "test-session"}, transport)
        link = _net.Link(producer)
    transport.producer = producer
    link.caps = frozenset((w.CAP_RESOURCES, w.CAP_PROGRAMS, w.CAP_SCENES, w.CAP_SCENE_PIECES))
    link.attached = True
    producer.links.add(link)

    def counted(work, step=None):
        """The seconds that count for ``work``, in the pass of ``step`` or outside a pass."""
        before = ring.publish_s
        if step is not None:
            ring.open_pass(step)
        work()
        if step is not None:
            ring.close_pass(step, time.perf_counter())
        while producer.pump_once():
            pass
        return ring.publish_s - before

    image = torch.ones(4, 4)

    def show():
        return ring.take_call("w", plan_show(image, 0), time.perf_counter(), (image, 0))

    def publish_now():
        with ring.immediate_publish(step=1):
            assert show()

    show()                                                     # the offer of the view
    link.subscribe(w.Subscribe(1, "w", 101))
    assert counted(show, step=1) == 1
    assert counted(publish_now) == 0
    assert counted(publish_now, step=2) == 0                   # also while a pass is open

    # The values of a series that a pass moves in one chunk count. A number of the script does not.
    ring.tap("loss", torch.ones(1))
    link.subscribe(w.Subscribe(2, "loss", 102))
    ring.flush(timeout=0)
    producer.pump_once()
    assert counted(lambda: ring.tap("loss", torch.ones(1)), step=3) == 1
    assert counted(lambda: ring.tap("loss", 0.5)) == 0

    # A resource version of a piece is an output of a pass. The status of a program is not.
    server = types.SimpleNamespace(ring=ring, producer=producer, closed=False, _programs_changed=lambda: None)
    port = _net_controls.ControlsPort(server, allow=True, native=native)
    sent = []
    monkeypatch.setattr(port, "_send", lambda target, frame: sent.append(frame))
    monkeypatch.setattr(port, "_kick", lambda: None)
    try:
        for cap, seconds in ((w.CAP_RESOURCES, 1), (w.CAP_PROGRAMS, 0)):
            before = ring.publish_s
            port.post(link, b"frame", cap)
            port.flush()
            assert ring.publish_s - before == seconds
        assert len(sent) == 2
    finally:
        port.detach()               # else its link stays a viewer of the programs of later tests

    # A batch that a program logs counts. A call of the script follows its own rate.
    route = _net_scene.route_of(ring)
    monkeypatch.setattr(route, "_active_view_id", lambda name, locked=False: (True, None))
    state = _scene.SceneState("s", "3d", "+y", None, 60.0)
    monkeypatch.setitem(_scene.SCENES, "s", state)
    link.scenes = _net_scene.LinkScenes()
    link.scenes.subs[3] = _net_scene.SubQueue(3, "s", 0.0, piece_form=True)
    route.subs["s"] = {(link, 3): link.scenes.subs[3]}

    def log(by_pass):
        batch = state.cameras["p"] = _scene.Batch("s", "p", w.PART_CAMERA, state.next_seq(), 0, False, {}, {},
                                                  None, arrays={}, by_pass=by_pass)
        route.queue(batch)
    # The pump of the native sender also makes and sends the frame of the batch.
    assert counted(lambda: log(True)) == (2 if native else 1)
    assert counted(lambda: log(False)) == 0
