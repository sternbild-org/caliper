"""caliper.serve(): the network route over wire protocol v3 (caliper/_net.py,
_net_ring.py, _net_dataview.py), tested with a websockets client and the codec
caliper/_wire.py. MPS cases skip without an MPS device."""
from __future__ import annotations

import asyncio
import gc
import json
import math
import os
import signal
import socket
import subprocess
import sys
import threading
import time
import types
from concurrent.futures import Future, ThreadPoolExecutor
from pathlib import Path

import numpy as np
import pytest
import torch
from _platform import posix_processes, records
from conftest import requires_cuda
from net_cases import (
    DEV,
    NATIVE,
    PKG,
    _pump_until,
    _wait_for_stall,
    _write_blocked,
    subscribe_and_join,
)
from net_cases import Client as Client
from net_cases import mode as mode
from net_cases import run as run
from net_cases import server as server
from net_cases import viewer_closed as viewer_closed
from net_helpers import RawViewer, confirm_attachment
from websockets.asyncio.client import connect
from websockets.exceptions import ConnectionClosed

import caliper
from caliper import _net
from caliper import _wire as w

if NATIVE:
    from caliper import _netio


@pytest.fixture
def no_heartbeat(monkeypatch):
    """No PING falls due. Name this fixture before `server` in a test whose peer stops its
    reader: that peer answers no PING, and the heartbeat could end the link before the event under test."""
    monkeypatch.setattr(w, "PING_INTERVAL_MS", 2**31 - 1)   # the largest interval that both senders take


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


@pytest.mark.parametrize("place", ["default", "child", "link", "none", "separate"])
def test_test_run_never_gets_the_app_data_folder_of_the_person(place, tmp_path, monkeypatch):
    """The lookups of the app follow the same rule (tests/commands/data_guard_run.cmake)."""
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("APPDATA", str(tmp_path))
    monkeypatch.delenv("XDG_DATA_HOME", raising=False)
    folder = Path(_net._platform.host().app_folder(str(tmp_path), os.environ, os.getcwd))
    link = tmp_path / "link"
    if place == "link":
        folder.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(folder.parent, target_is_directory=True)
    given = {"default": folder, "child": folder / "inside", "link": link / folder.name / "inside", "none": "",
             "separate": folder.with_name(folder.name + "-test")}[place]
    monkeypatch.setenv("CALIPER_DATA_DIR", str(given))
    server = types.SimpleNamespace(identity={"id": "clp-fixture"})
    lookups = (_net.hub_file, lambda: _net.StreamFile(server, None).path)
    if place == "separate":
        assert [Path(lookup()).relative_to(given).parts[0] for lookup in lookups] == ["hub.json", "streams"]
    else:
        text = "has no data folder of its own" if place == "none" else "was given a data folder inside your app-data folder"
        for lookup in lookups:
            with pytest.raises(_net.AppDataRefused, match=rf"a test run \(CALIPER_TEST_\w+ is set\) {text}"):
                lookup()
    assert not folder.exists()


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


def test_message_before_hello_refusal(server):
    async def go():
        async with connect(server.stream_url, max_size=None, open_timeout=None,
                           close_timeout=None, ping_interval=None) as ws:
            await ws.send(w.encode(w.Ping(1)))
            assert w.decode(await ws.recv()) == w.Error(w.ERR_BAD_REQUEST, "the first message is hello", fatal=True)
    run(go())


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


def test_subscription_refusals(server):
    async def go():
        async with Client(server) as client:
            caliper.show(torch.zeros(2, 2), "weights", rate=0)
            for sub in range(1, w.MAX_SUBSCRIPTIONS + 1):
                assert (await client.subscribe(sub, "weights")).error is None
            extra = await client.subscribe(w.MAX_SUBSCRIPTIONS + 1, "weights")
            assert extra.error == {"code": w.ERR_LIMIT,
                                   "message": f"at most {w.MAX_SUBSCRIPTIONS} subscriptions per connection"}

            await client.send(w.Attach(None))
            await client.expect(w.Views, lambda msg: msg.session is None)
            await client.send(w.Subscribe(1, "weights", 1))
            reply = await client.expect(w.ViewReply)
            assert reply.error == {"code": w.ERR_NOT_ATTACHED, "message": "attach to a session first"}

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


def test_missing_viewer_page_text(mode, monkeypatch, tmp_path):
    monkeypatch.setenv("CALIPER_WEB_DIR", str(tmp_path))
    with caliper.serve(port=0) as server:
        _, _, body = _http(server.port, "/", {"Host": f"127.0.0.1:{server.port}"})
        assert body == (b"<!doctype html><meta charset=utf-8><title>Caliper</title>"
                        b"<p>The Caliper viewer assets are not built.</p>\n")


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
