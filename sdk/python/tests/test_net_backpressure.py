"""Network snapshot backpressure and retained snapshot storage."""
from __future__ import annotations

import asyncio
import gc
import os
import select
import socket
import subprocess
import threading
import weakref

import numpy as np
import pytest
import torch
from net_cases import (
    DEV,
    Client,
    _wait_for_stall,
    run,
    subscribe_and_join,
)
from net_cases import cadence as cadence
from net_cases import mode as mode
from net_cases import server as server
from net_helpers import RawViewer

import caliper
from caliper import _net
from caliper import _wire as w
from conftest import DEVICES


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


def test_control_queue_close_reason(server, mode):
    """A frame larger than the queue budget fills the queue before the writer can drain it."""
    from websockets.exceptions import ConnectionClosed

    async def go():
        async with Client(server) as viewer:
            frame = bytes(_net.MAX_CONTROL_BYTES + 1)
            if mode == "native":
                connection, = server.stats()["connections"]
                assert not server.nio.send(connection["id"], frame)
            else:
                link, = server.producer.links
                server._call_on_loop(lambda: link.push(frame))
            with pytest.raises(ConnectionClosed) as closed:
                while True:
                    await viewer.ws.recv()
            assert closed.value.rcvd.code == _net.CLOSE_OVERFLOW
            assert closed.value.rcvd.reason == "control queue full"

    run(go())


@pytest.mark.parametrize("source", ["reader", "heartbeat"])
def test_full_control_queue_on_input_or_ping(source, monkeypatch):
    from types import SimpleNamespace
    from unittest.mock import AsyncMock

    monkeypatch.setattr(_net, "MAX_CONTROL_FRAMES", 0)
    link = _net.Link(SimpleNamespace(identity={"id": "run"}, counters={"overflow_closed": 0}))
    listener = _net._Listener(None)

    async def go():
        if source == "reader":
            ws = SimpleNamespace(protocol=SimpleNamespace(close_sent=None),
                                 recv=AsyncMock(side_effect=[w.encode(w.Attach("other"))]))
            await listener._reader(ws, link)
        else:
            monkeypatch.setattr(w, "PING_INTERVAL_MS", 0)
            assert not link.push(w.encode(w.Ping(1)))
            await listener._heartbeat(link)

    with pytest.raises(_net._Fatal) as failure:
        run(go())
    assert failure.value.code == _net.CLOSE_OVERFLOW
    assert failure.value.reason == "control queue full"
