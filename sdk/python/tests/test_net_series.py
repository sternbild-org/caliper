"""Network publication and retention of series values."""
from __future__ import annotations

import collections
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import pytest
import torch
from net_cases import Client, run
from net_cases import mode as mode
from net_cases import server as server
from net_helpers import RawViewer

import caliper
from caliper import _net
from caliper import _wire as w
from conftest import DEVICES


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


@pytest.mark.gpu(device="cuda")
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
