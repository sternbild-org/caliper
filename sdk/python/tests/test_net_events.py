"""Viewer event delivery, queues, and worker exit."""
from __future__ import annotations

import asyncio
import os
import signal
import subprocess
import sys
import threading
import types

import pytest
from _platform import posix_processes
from net_cases import (
    PKG,
    Client,
    run,
)
from net_cases import mode as mode
from net_cases import server as server
from net_cases import viewer_closed as viewer_closed
from run_thread import RunThread

import caliper
from caliper import _net
from caliper import _wire as w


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

    closer = RunThread(run_close, in_complete.set)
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


EXIT_SIGNAL = r"""
import contextlib, io, os, signal, sys
import caliper
from caliper import _platform

order, = sys.argv[1:]
if order == "local":
    route = caliper._attach_transport(object())
    target = caliper
else:
    with contextlib.redirect_stdout(io.StringIO()):
        route = caliper.serve(port=0)
    target = route

if order == "restored":
    @contextlib.contextmanager
    def drain(*args, original=_platform.drain_signals):
        with original(*args):
            yield
        _platform.drain_signals = original
        signal.raise_signal(signal.SIGTERM)
    _platform.drain_signals = drain
else:
    def stop(original=target.close):
        target.close = original
        signal.raise_signal(signal.SIGTERM)
        original()
    target.close = stop

publisher = caliper._ROUTES.publisher()

def finish(original=publisher.stop):
    original()
    if route.closed and not caliper._ROUTES.current() and caliper._ROUTES.server() is None:
        os.write(1, b"closed\n")

publisher.stop = finish
"""


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
@pytest.mark.parametrize("order", ["before", "restored", "local"])
def test_sigterm_at_exit_finishes_cleanup_and_sets_the_status(mode, tmp_path, order):
    out = subprocess.run(
        [sys.executable, "-c", EXIT_SIGNAL, order], text=True, capture_output=True,
        env=dict(os.environ, CALIPER_DATA_DIR=str(tmp_path), PYTHONPATH=str(PKG.parent)),
    )
    assert (out.returncode, out.stdout) == (128 + signal.SIGTERM, "closed\n"), out.stderr


# Hold the last handoff until the network thread sees an abort. Both senders
# use this handoff before they finish a close. A normal end cannot wake the
# main thread in place of the signal.
DRAIN = r"""
import atexit, contextlib, io, os, selectors, signal, sys, threading
import caliper

where, name, order = sys.argv[1:]
stop = getattr(signal, name)
if order == "before":
    signal.signal(signal.SIGCHLD, lambda *_: None)
elif order == "loader":
    from torch.utils.data import DataLoader
    list(DataLoader(["sample"], num_workers=1))
    assert callable(signal.getsignal(signal.SIGCHLD))
elif order == "faulthandler":
    assert signal.getsignal(signal.SIGSEGV) is None
with contextlib.redirect_stdout(io.StringIO()):
    server = caliper.serve(port=0)
if order == "after":
    signal.signal(signal.SIGCHLD, lambda *_: None)
assert hasattr(server, "nio") == (os.environ["CALIPER_NETIO"] == "1")

if order == "high":
    import resource
    # select() has a 1024-bit fd_set. Reserve the next four descriptors
    # for the signal and completion socket pairs.
    size = 1024
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    if soft != resource.RLIM_INFINITY and soft < size + 4:
        resource.setrlimit(resource.RLIMIT_NOFILE, (size + 4, hard))
    while os.open(os.devnull, os.O_RDONLY) < size - 1:
        pass

if order == "output":
    @atexit.register
    def report():
        print("exit hook")
        sys.stderr.write("diagnostic")

release = threading.Event()
pending = []

def handoff(busy, original=server._handed_over):
    release.wait()
    os.write(1, b"abort\n" if server._aborting.is_set() else b"normal\n")
    return original(busy)

def abort(original=server._request_abort):
    original()
    release.set()

def deliver():
    if pending:
        action, signum, frame = pending.pop()
        if order == "second":
            signal.raise_signal(stop)
        action(signum, frame)

def wait():
    del server._ended.wait
    if order not in ("first", "second"):
        signal.raise_signal(stop)
        try:
            server._ended.wait()
        finally:
            release.set()  # Let the sender end if the system wait raises.
        return
    # Model the interpreter lock release. The OS writes the real signal
    # byte now, but Python cannot run its action until the system wait wakes.
    action = signal.signal(stop, lambda signum, frame: pending.append((action, signum, frame)))
    signal.raise_signal(stop)
    signal.signal(stop, action)
    server._ended.wait()
    deliver()

def readable(*args, original=selectors.PollSelector.select):
    ready = original(*args)
    if threading.current_thread() is threading.main_thread():
        deliver()
    return ready

def lock_wait(event, *args, original=threading.Event.wait):
    if event is server._ended:
        # A lock cannot see the byte. Let the sender end by its own rule
        # or let the second signal interrupt it.
        if order == "second":
            deliver()
        else:
            release.set()
    return original(event, *args)

server._handed_over, server._request_abort = handoff, abort
server._ended.wait = wait
selectors.PollSelector.select, threading.Event.wait = readable, lock_wait
if where == "close":
    try:
        caliper.close()
    finally:
        if server.closed and not server._thread.is_alive() and caliper._ROUTES.server() is None:
            os.write(1, b"closed\n")
    os.write(1, b"returned\n")
"""


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
@pytest.mark.parametrize("where", ["close", "exit"])
@pytest.mark.parametrize("stop", ["SIGTERM", "SIGINT"])
@pytest.mark.parametrize("order", ["first", "second"])
def test_signal_wakes_the_drain_before_the_sender_ends(mode, tmp_path, where, stop, order):
    out = subprocess.run(
        [sys.executable, "-c", DRAIN, where, stop, order], text=True, capture_output=True, check=False,
        env=dict(os.environ, CALIPER_DATA_DIR=str(tmp_path), PYTHONPATH=str(PKG.parent)),
    )
    # An uncaught Ctrl-C ends a script by signal. At exit Python reports
    # KeyboardInterrupt and keeps the script status.
    status = 128 + signal.SIGTERM if stop == "SIGTERM" else (-signal.SIGINT if where == "close" else 0)
    expected = "abort\nclosed\n" if where == "close" else "abort\n"
    assert (out.returncode, out.stdout) == (status, expected), out.stderr
    assert ("KeyboardInterrupt" in out.stderr) == (stop == "SIGINT"), out.stderr


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
@pytest.mark.parametrize("case", ["high", "before", "after", "loader", "faulthandler"])
def test_sigterm_aborts_the_drain_in_a_training_process(mode, tmp_path, case):
    flags = ["-X", "faulthandler"] if case == "faulthandler" else []
    out = subprocess.run(
        [sys.executable, *flags, "-c", DRAIN, "close", "SIGTERM", case], text=True, capture_output=True,
        env=dict(os.environ, CALIPER_DATA_DIR=str(tmp_path), PYTHONPATH=str(PKG.parent)),
    )
    assert (out.returncode, out.stdout) == (128 + signal.SIGTERM, "abort\nclosed\n"), out.stderr


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
def test_sigterm_at_exit_flushes_the_output_of_an_earlier_hook(mode, tmp_path):
    env = dict(os.environ, CALIPER_DATA_DIR=str(tmp_path), PYTHONPATH=str(PKG.parent))
    env.pop("PYTHONUNBUFFERED", None)
    out = subprocess.run(
        [sys.executable, "-c", DRAIN, "exit", "SIGTERM", "output"], text=True, capture_output=True, env=env,
    )
    assert out.returncode == 128 + signal.SIGTERM, out.stderr
    assert out.stdout == "abort\nexit hook\n"
    assert out.stderr.endswith("diagnostic")


# A fresh interpreter owns its signal table. A test runner can have a
# handler or an event loop of its own.
HOST = r"""
import contextlib, io, os, signal, sys
import caliper

case, = sys.argv[1:]
if case == "closed":
    # Reserve two lower numbers for the wakeup sockets. In the other
    # order one of these sockets can reuse the closed descriptor itself.
    spare = os.pipe()
read, write = os.pipe()
os.set_blocking(read, False)
os.set_blocking(write, False)
exchange = signal.set_wakeup_fd
previous = exchange(write)
calls, handled = [], []

def handler(signum, frame):
    handled.append(signum)

def fail(signum, frame):
    raise RuntimeError("host signal")

def interrupt(frame, event, arg):
    # The first Python instruction after the descriptor exchange is the
    # store if the caller keeps the old descriptor in a local variable.
    if event == "opcode":
        sys.settrace(None)
        signal.signal(signal.SIGUSR1, fail)
        signal.raise_signal(signal.SIGUSR1)
    return interrupt

def replace(fd):
    host = exchange(fd)
    calls.append(fd)
    if case == "exchange" and host == write:
        signal.raise_signal(signal.SIGINT)
    if (case == "take" and host == write) or (case == "restore" and fd == write):
        caller = sys._getframe(1)
        caller.f_trace = interrupt
        caller.f_trace_opcodes = True
        sys.settrace(interrupt)
    return host

foreign = case in ("SIGTERM", "SIGINT")
if foreign or case == "SIGUSR1":
    number = getattr(signal, case)
    signal.signal(number, handler)
signal.set_wakeup_fd = replace
with contextlib.redirect_stdout(io.StringIO()):
    server = caliper.serve(port=0)

if case in ("closed", "reused"):
    if case == "closed":
        for fd in spare:
            os.close(fd)
    os.close(write)
    caliper.close()
    assert exchange(previous) == -1
    os.close(read)
    sys.exit(0)

def check_host():
    assert signal.getsignal(number) is handler
    assert exchange(write) == write
    assert not calls

if foreign:
    check_host()
    if case == "SIGINT":
        assert signal.getsignal(signal.SIGTERM) is caliper._terminate

def wait(original=server._ended.wait):
    if foreign:
        check_host()
        signal.raise_signal(number)
    original()
    if case == "SIGUSR1":
        assert signal.getsignal(number) is handler
        signal.raise_signal(number)
    if case in ("tail", "restore"):
        # No further wait can read this byte.
        signal.raise_signal(signal.SIGINT)
    if case == "error":
        raise RuntimeError("after the network thread ended")

class Lock:
    # The handler runs at the first instruction after the wait stored its
    # completion socket and released the lock.
    def __init__(self, lock):
        self.lock = lock

    def __enter__(self):
        self.lock.acquire()

    def __exit__(self, *exc):
        self.lock.release()
        if server._ended._writer is not None:
            server._ended._lock = self.lock
            signal.signal(signal.SIGUSR1, fail)
            signal.raise_signal(signal.SIGUSR1)

if case == "register":
    server._ended._lock = Lock(server._ended._lock)
server._ended.wait = wait
try:
    caliper.close()
except KeyboardInterrupt:
    assert case in ("exchange", "tail")
except RuntimeError as exc:
    if case in ("take", "restore", "register"):
        assert str(exc) == "host signal"
    else:
        assert case == "error" and str(exc) == "after the network thread ended"
else:
    assert foreign or case == "SIGUSR1"
finally:
    signal.set_wakeup_fd = exchange
    assert exchange(previous) == write
    os.close(write)
if case == "register":
    # The network thread must not write to the closed completion socket.
    assert server._ended._writer is None
if case in ("take", "register"):
    # The exception preceded the end of the network thread.
    del server._ended.wait
    server.abort()
if foreign or case == "SIGUSR1":
    assert signal.getsignal(number) is handler and handled == [number]
if case != "SIGINT":
    assert signal.getsignal(signal.SIGINT) is signal.default_int_handler
if case != "SIGTERM":
    assert signal.getsignal(signal.SIGTERM) is signal.SIG_DFL
if foreign:
    assert not calls
else:
    assert calls and calls[0] != write and calls[-1] == write
if case != "error":
    expected = number if foreign or case == "SIGUSR1" else signal.SIGINT
    if case in ("take", "register"):
        expected = signal.SIGUSR1
    if case == "restore":
        # The script receives the new signal directly before the final forward.
        assert os.read(read, 1) == bytes([signal.SIGUSR1])
    assert os.read(read, 1) == bytes([expected])
assert os.read(read, 1) == b""
os.close(read)
"""


@pytest.mark.skipif(not posix_processes, reason="POSIX process signals")
@pytest.mark.parametrize("case", [
    "SIGTERM", "SIGINT", "SIGUSR1", "tail", "exchange", "error", "take", "register", "restore", "closed", "reused",
])
def test_drain_preserves_the_host_signal_state(mode, tmp_path, case):
    out = subprocess.run(
        [sys.executable, "-c", HOST, case], text=True, capture_output=True, check=False,
        env=dict(os.environ, CALIPER_DATA_DIR=str(tmp_path), PYTHONPATH=str(PKG.parent)),
    )
    assert out.returncode == 0, out.stderr
