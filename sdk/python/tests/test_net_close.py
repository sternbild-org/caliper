"""Network shutdown with queued frames and close records."""
from __future__ import annotations

import asyncio
import errno
import json
import os
import signal
import socket
import struct
import threading
from concurrent.futures import Future, ThreadPoolExecutor

import numpy as np
import pytest
import torch
from net_cases import (
    DEV,
    NATIVE,
    Client,
    _wait_for_stall,
    run,
)
from net_cases import mode as mode
from net_cases import server as server
from net_cases import viewer_closed as viewer_closed
from net_helpers import RawViewer
from run_thread import RunThread

import caliper
from caliper import _net
from caliper import _wire as w


def _assert_ended(server, port):
    assert server.closed and caliper._ROUTES.server() is None
    with pytest.raises(OSError):
        socket.create_connection(("127.0.0.1", port), timeout=None).close()
    server._thread.join()
    assert not any(t.name == "caliper.net" and t.is_alive() for t in threading.enumerate())


def test_shutdown_with_frames_queued(server):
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
                closing = asyncio.create_task(asyncio.to_thread(caliper.close))
                await asyncio.to_thread(server._ending.wait)
            finally:
                c.ws.transport.resume_reading()
            snapshot = await c.expect(w.Snapshot, lambda m: m.seq == final)
            assert snapshot.seq == final
            assert (await c.expect(w.Bye)).reason == w.BYE_NORMAL
            await closing
    run(go())
    end = server.stats()["last_close"]
    assert end["requested_reason"] == w.BYE_NORMAL
    assert end["delivery"] == "sent" and end["unsent_bytes"] == 0
    _assert_ended(server, port)


@pytest.mark.parametrize("mode", ["python"], indirect=True)
@pytest.mark.parametrize("end_request", ["abort", "second-stop"])
def test_a_stop_after_the_event_loop_closed_has_no_work(server, monkeypatch, end_request):
    """The event loop closes before the server is marked closed. The network thread makes the
    second request between the two, thus the order is certain."""
    complete_end = server._complete_end
    request = Future()

    def request_first():
        try:
            assert server._loop.is_closed() and not server.closed
            request.set_result(server.abort() if end_request == "abort" else caliper._terminate(signal.SIGTERM, None))
        except BaseException as exc:
            request.set_exception(exc)
        complete_end()

    monkeypatch.setattr(server, "_complete_end", request_first)
    server.close()
    request.result()
    assert server.closed and server.stats()["last_close"] is None


def _block_writes(server, viewer):
    """Queue a frame that cannot leave: the viewer reads nothing more, and the frame is larger than
    the two socket buffers together. A buffer with a set size does not grow, thus the block does
    not depend on the limits of the kernel. The test cannot reach the socket of the native sender,
    and there the frame is only larger than the default limit of a send buffer. Return the call that
    publishes the frame, and the size of the frame."""
    big = torch.randn(2048, 2048, device=DEV)
    show = lambda: caliper.show(big, name="big", rate=0)  # noqa: E731
    viewer.send(w.Hello("viewer"))
    viewer.expect(lambda m: isinstance(m, w.Views) and m.session == server.session, "attached stream list")
    if not hasattr(server, "nio"):
        ws, = server._listener.conns
        sender = ws.transport.get_extra_info("socket")
        sender.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 64 << 10)
        assert (sender.getsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF)
                + viewer.s.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF)) < big.nbytes
    show()  # The first call registers the offer.
    viewer.expect(lambda m: isinstance(m, w.Views) and any(
        v["name"] == "big" and v["sources"] for v in m.views), "the offer")
    viewer.send(w.Subscribe(1, "big", 1, max_rate=240.0, data_view={"budget": {"max_extent": 2048}}))
    viewer.expect(lambda m: isinstance(m, w.ViewReply) and m.sub == 1, "the subscription")
    assert show()
    return show, big.nbytes


@pytest.mark.parametrize("end_request", ["abort", "second-stop"])
def test_an_abort_drops_output_that_the_peer_blocks(server, mode, end_request):
    port = server.port
    with ThreadPoolExecutor() as pool, RawViewer(server) as viewer:
        show, size = _block_writes(server, viewer)
        run(_wait_for_stall(server, show, replacements=1))
        if end_request == "second-stop":
            with pytest.raises(SystemExit):
                caliper._terminate(signal.SIGTERM, None)
        closing = pool.submit(caliper.close)
        server._ending.wait()
        if end_request == "abort":
            server.abort()
        elif mode == "python":
            # Queue both wakes before the transport drops its buffer.
            def repeat_stop():
                caliper._terminate(signal.SIGTERM, None)
                caliper._terminate(signal.SIGTERM, None)

            server._loop.call_soon_threadsafe(repeat_stop)
        else:
            caliper._terminate(signal.SIGTERM, None)
        closing.result()                     # the peer stays open until the abort takes effect
    end = server.stats()["last_close"]
    assert end["requested_reason"] == (w.BYE_CANCELLED if end_request == "second-stop" else w.BYE_NORMAL)
    limit = "" if mode == "python" else (
        f" A kernel that permits a send buffer larger than the frame of {size} bytes can take the whole output."
        " On such a kernel this is a limit of the test and not a fault of the sender.")
    assert end["delivery"] == "lost" and end["unsent_bytes"] > 0, (
        f"the output left before the abort: delivery {end['delivery']}, unsent_bytes {end['unsent_bytes']}.{limit}")
    _assert_ended(server, port)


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
    with RawViewer(server) as viewer:
        _block_writes(server, viewer)
        viewer_closed.wait()
    assert len(blocked) == 1 and blocked[0] > 0
    assert not server.stats()["connections"]
    end = server.stats()["last_close"]
    assert end.pop("unsent_bytes") >= blocked[0]
    assert end == {"id": end["id"], "code": 1006, "reason": "the peer stopped reading the socket output",
                   "initiated_here": False, "delivery": "lost"}


@pytest.mark.parametrize("mode", ["python"], indirect=True)
def test_write_interval_ends_a_close_that_the_peer_blocks(server, monkeypatch):
    """The close keeps its reason and reports the loss, without an abort. The watch of the
    connection starts its first interval at the request of the close, thus the request is first."""
    monkeypatch.setattr(_net, "WS_WRITE_TIMEOUT_MS", 50)
    requested = asyncio.Event()
    request, watch = _net._Listener._request, _net._Listener._watch_writes

    def record_request(listener, ws, link, code, reason):
        request(listener, ws, link, code, reason)
        requested.set()

    async def watch_after_request(listener, ws):
        await requested.wait()
        await watch(listener, ws)

    monkeypatch.setattr(_net._Listener, "_request", record_request)
    monkeypatch.setattr(_net._Listener, "_watch_writes", watch_after_request)
    with RawViewer(server) as viewer:
        _block_writes(server, viewer)
        server.close()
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
            # A failed close cannot send the frame that ends the viewer's read.
            closing = RunThread(server.close, lambda: viewer.s.shutdown(socket.SHUT_RD))
            closing.start()
            try:
                while viewer.next() is not None:
                    pass
                viewer.send_close(1001, "answer")
            finally:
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
    # A failed close can exit before the pump calls hold.
    closer = RunThread(server.close, held.set)
    closer.start()
    try:
        held.wait()
        routed = caliper._ROUTES.series_tap(), server._route in caliper._ROUTES.current()
        caliper.series(x.mean(), name="loss")
        caliper.series(1.0, name="late")
        accepted = server.ring.series["loss"].accepted, "late" in server.ring.series
    finally:
        trained.set()
        closer.join()
    assert routed == (None, False)
    assert accepted == (before, False)
    assert server.closed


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
