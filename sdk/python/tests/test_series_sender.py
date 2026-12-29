"""A sender chooses the SERIES form for each connection."""
from net_cases import Client, run
from net_cases import mode as mode
from net_cases import server as server

from caliper import _net
from caliper import _wire as w
from caliper._convert import SERIES_CAPACITY


class Viewer(Client):
    def __init__(self, server, *caps):
        super().__init__(server)
        self.caps = list(caps)

    async def send(self, msg):
        if isinstance(msg, w.Hello):
            msg.capabilities = self.caps
        await super().send(msg)


def test_series_sender_negotiates_each_peer(server):
    ring = server.ring
    ring._view("loss", w.Kind.SERIES, 0, w.Kind.SERIES, {"sources": []})
    state = ring.series["loss"]
    state.by_step = True

    def publish(pairs):
        with ring.lock:
            state.q.extend((value, 0, step, w.STAMP_ABSENT) for step, value in pairs)
            state.accepted += len(pairs)
            state.queued += len(pairs)
        ring._wake()

    async def exercise():
        async with (Viewer(server, "series_steps") as new, Viewer(server, "timelines") as old,
                    Viewer(server) as plain):
            assert "series_steps" in new.welcome.capabilities
            for client in (new, old, plain):
                await client.subscribe(1, "loss")
            for i, (step, value) in enumerate([(2, 1), (17, 2), (9, 3), (17, 4), (9, 5), (9, 6)]):
                publish([(step, value)])
                msg = await new.expect(w.Series)
                assert msg.steps.array().tolist() == [step] and msg.replace_from == step
                assert msg.values.array().tolist() == [value] and msg.total == i + 1
                for client in (old, plain):
                    msg = await client.expect(w.Series)
                    assert msg.steps is None and msg.start == i and msg.total == i + 1
                    assert msg.values.array().tolist() == [value]
                    if client is old:
                        assert msg.stamps.array().tolist() == [[step, w.STAMP_ABSENT]]
                    else:
                        assert msg.stamps is None
            async with Viewer(server, "series_steps") as late:
                await late.subscribe(2, "loss")
                msg = await late.expect(w.Series)
                assert msg.steps.array().tolist() == [2, 9]
                assert msg.values.array().tolist() == [1, 6]

    run(exercise())


def test_step_cut_survives_coalescence_and_eviction(monkeypatch):
    history = _net._StepHistory()
    sub = _net.Sub(1, "loss", 1, w.Kind.SERIES, {}, 0, 0)
    caps = {"series_steps"}
    history.join(sub, SERIES_CAPACITY)
    history.append([1, 2, 3, 4], 0, [(s, w.STAMP_ABSENT) for s in [2, 17, 9, 17]], by_step=True)
    assert history.values(history.first(), history.total).tolist() == [1, 3, 4]
    assert history.stamps_slice(history.first(), history.total)[:, 0].tolist() == [2, 9, 17]
    first = history.message(sub, caps)
    assert list(first.steps) == [2, 9, 17] and first.replace_from == 2
    history.append(range(SERIES_CAPACITY + 1), 0,
                   [(9 + i, w.STAMP_ABSENT) for i in range(SERIES_CAPACITY + 1)])
    monkeypatch.setattr(w, "SERIES_MAX_VALUES", SERIES_CAPACITY // 2)
    a = history.message(sub, caps)
    history.append([5], 0, [(9, w.STAMP_ABSENT)])
    b = history.message(sub, caps)
    assert a.replace_from == b.replace_from == 9 and a.steps[0] == 10
    assert a.start + len(a.values) == b.start and b.start + len(b.values) == a.total == b.total
    assert b.steps[-1] == 9 + SERIES_CAPACITY
    assert history.message(sub, caps).values.tolist() == [5]
