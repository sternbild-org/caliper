"""Shared network test fixtures, viewer, and publication helpers."""
from __future__ import annotations

import asyncio
import threading
import time
from pathlib import Path

import pytest
import torch
from net_helpers import close_viewer, confirm_attachment

import caliper
from caliper import _net
from caliper import _wire as w

PKG = Path(caliper.__file__).resolve().parent
websockets = pytest.importorskip("websockets")
from websockets.asyncio.client import connect  # noqa: E402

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
    from test_ring import _Clock

    from caliper import _net_native, _net_ring, _snapshot_dispatch, _stream_calls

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
        for module in (_snapshot_dispatch, _stream_calls, _net, _net_ring, _net_native):
            hooks.setattr(module, "time", clock)
        yield advance
