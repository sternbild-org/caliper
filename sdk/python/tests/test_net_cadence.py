"""Network snapshot and series cadence."""
from __future__ import annotations

import pytest
import torch
from net_cases import (
    Client,
    run,
    subscribe_and_join,
)
from net_cases import cadence as cadence
from net_cases import mode as mode
from net_cases import server as server

import caliper
from caliper import _wire as w
from conftest import DEVICES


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
