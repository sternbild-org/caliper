"""The step of a held run is the step of its newest data (docs/python/run-control.md).

Each case runs on both senders of caliper.serve() with a websockets viewer, which announces "timelines", thus each
value has the step of its call. The script pauses itself after it sent the data of a known step, and the loop has no
other end than its last step. The tests wait only on messages and on the loop thread.
"""
from __future__ import annotations

import asyncio
import threading
import types

import pytest
from run_thread import RunThread

torch = pytest.importorskip("torch")
pytest.importorskip("websockets")

import caliper  # noqa: E402
from caliper import _wire as w  # noqa: E402
# Pytest resolves make_server, mode and ctl by name for the server fixture.
from test_net_controls import CAPS, Viewer, ctl, make_server, mode, run, server  # noqa: E402,F401

STEPS = 8
PAUSE = 3                      # the step whose data the script has sent when it pauses itself


def _send(names):
    """The data of one step: a value of the host and a value that waits in chunks, as a loss does."""
    for name in names:
        caliper.series(torch.tensor(1.0) if name == "tensor" else 1.0, name)


def _watch(script, pace=0.0):
    ctl = script.ctl
    model = torch.nn.Linear(4, 1)
    optimizer = torch.optim.SGD(model.parameters(), lr=0.01)
    script.handle = caliper.watch(model, optimizer, activations=False, groups=False, scene=False, pace=pace)
    for _ in range(STEPS):
        optimizer.zero_grad()
        model(torch.ones(2, 4)).square().mean().backward()
        _send(["before"])                                 # beside the loss of the same model
        if ctl.n == PAUSE:
            caliper.pause()
        optimizer.step()
        _send(["after"])


def _last(script):
    for _ in range(STEPS):
        _send(["tensor", "float"])
        if script.ctl.n == PAUSE:
            caliper.pause()
        caliper.step()


def _first(script):
    for _ in range(STEPS):
        caliper.step()
        _send(["tensor", "float"])
        if script.ctl.n == PAUSE:
            caliper.pause()


def _numbered(script):
    for i in range(STEPS):
        caliper.step(i)
        _send(["tensor", "float"])
        if i == PAUSE:
            caliper.pause()


class _Script:
    """The loop on a thread. The finish holds it as ``ManagedRun.finish`` does, until the test ends. An error of the
    loop ends the waits of the viewer, and the case raises it."""

    def __init__(self, ctl, loop, finish=False):
        self.ctl, self.loop, self.finish = ctl, loop, finish
        self.handle = None                    # the watch of the loop
        self.reached = threading.Event()      # the loop is at the place that the viewer waits for
        self.finished = types.SimpleNamespace(stopping=False)
        self.thread = RunThread(self._run, self.reached.set)

    def _run(self):
        self.loop(self)
        if self.finish:
            self.ctl._wait(finished_run=self.finished)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *exc):
        self.finished.stopping = True
        self.ctl._release()
        if self.handle is not None:
            self.handle.remove()              # ends the hold of a pace too
        with self.ctl.lock:
            self.ctl.cond.notify_all()
        self.thread.join()
        assert self.thread.error is None, self.thread.error


def _newest(viewer, held):
    """The step of the newest value of each series that came before the state ``held``."""
    out = {}
    for m in viewer.seen:
        if m is held:
            return out
        if isinstance(m, w.Series):
            out[m.view] = m.stamps.array()[-1].tolist()[0]
    raise AssertionError("the viewer did not see this state")


@pytest.mark.parametrize("loop, names", [
    (_watch, ["loss", "before", "after"]),
    (_last, ["tensor", "float"]),
    (_first, ["tensor", "float"]),
    (_numbered, ["tensor", "float"]),
], ids=["watch", "last_call", "first_call", "numbered"])
def test_a_held_run_has_the_step_of_its_newest_data(server, ctl, loop, names):
    """After a pause and after each of two single steps, the step of the run is the step of the newest
    data, and that data came before the state. The step goes up by one at each single step."""
    finish = loop is _watch

    async def go():
        async with Viewer(server, caps=CAPS + [w.CAP_TIMELINES, w.CAP_FINISHED_RUNS]) as v:
            with _Script(ctl, loop, finish):
                paused = await v.state(lambda m: m.run["state"] == "paused")
                assert paused.run["step"] == PAUSE
                for sub, name in enumerate(names, 1):    # the server keeps the earlier values
                    await v.send(w.Subscribe(sub, name, sub))
                    m = await v.expect(w.Series, lambda m, n=name: m.view == n)
                    assert m.stamps.array()[-1].tolist()[0] == PAUSE, name
                for step in (PAUSE + 1, PAUSE + 2):
                    assert (await v.control("step", count=1)).status == "ok"
                    held = await v.state(lambda m, s=step: m.run["state"] == "paused" and m.run["step"] >= s)
                    assert held.run["step"] == step
                    assert _newest(v, held) == dict.fromkeys(names, step)
                assert (await v.control("resume")).status == "ok"
                if finish:
                    end = await v.state(lambda m: m.run["state"] == "finished")
                    # Each update is done. No batch measured the final model, thus the loss is one step below.
                    assert end.run["step"] == STEPS
                    assert _newest(v, end) == {"loss": STEPS - 1, "before": STEPS - 1, "after": STEPS}
    run(go())


def _pictures(script):
    """A view whose values are the step of its call. At step PAUSE + 5 the view call comes after the pause."""
    ctl = script.ctl
    for _ in range(PAUSE + 6):
        if ctl.n == PAUSE:
            caliper.pause()
        if ctl.n == PAUSE + 5:
            script.reached.set()                          # the checkpoint before this step is behind the script
            with ctl.cond:
                ctl.cond.wait_for(lambda: ctl.state != "running" or script.finished.stopping)
        caliper.show(torch.full((4, 4), float(ctl.n)), "picture")
        caliper.step()


def test_a_held_run_shows_the_view_of_its_step_at_any_rate(server, ctl):
    """The step that ends in a hold takes a snapshot of each view that the script calls after the pause, also when
    the rate of the subscription allows none. The snapshot comes before the state of the held run."""
    async def go():
        async with Viewer(server, caps=CAPS + [w.CAP_TIMELINES]) as v:
            with _Script(ctl, _pictures) as script:
                await v.state(lambda m: m.run["state"] == "paused")
                await v.send(w.Subscribe(1, "picture", 1, max_rate=0.001))

                async def held_at(step):
                    held = await v.state(lambda m: m.run["state"] == "paused" and m.run["step"] >= step)
                    assert held.run["step"] == step
                    before = [m for m in v.seen[:v.seen.index(held)] if isinstance(m, w.Snapshot)]
                    assert set(before[-1].data.array().ravel().tolist()) == {float(step)}

                for step, count in ((PAUSE + 1, 1), (PAUSE + 2, 1), (PAUSE + 4, 2)):
                    assert (await v.control("step", count=count)).status == "ok"
                    await held_at(step)
                assert (await v.control("resume")).status == "ok"
                await asyncio.to_thread(script.reached.wait)
                assert (await v.control("pause")).status == "ok"
                await held_at(PAUSE + 5)
    run(go())


def test_a_pause_in_the_hold_of_a_paced_run_has_the_step_of_the_data(server, ctl, monkeypatch):
    """The pace holds the checkpoint before the update. A pause ends that hold, and the run then has the
    step of the loss that the script sent before it."""
    script = _Script(ctl, lambda script: _watch(script, pace=1e9))
    hold = ctl.hold

    def entered(*args, **kwargs):
        script.reached.set()
        hold(*args, **kwargs)

    monkeypatch.setattr(ctl, "hold", entered)

    async def go():
        async with Viewer(server, caps=CAPS + [w.CAP_TIMELINES]) as v:
            with script:
                await v.expect(w.Views, lambda m: "loss" in {x["name"] for x in m.views})
                await v.send(w.Subscribe(1, "loss", 1))
                await asyncio.to_thread(script.reached.wait)     # a pause before the hold would hold the checkpoint
                for step, op in ((0, {"op": "pause"}), (1, {"op": "step", "count": 1})):
                    assert (await v.control(**op)).status == "ok"
                    held = await v.state(lambda m, s=step: m.run["state"] == "paused" and m.run["step"] >= s)
                    assert held.run["step"] == step
                    assert _newest(v, held) == {"loss": step}
    run(go())


def test_a_held_demo_run_has_the_probe_of_its_step(server, ctl, monkeypatch):
    """The MNIST demo takes a probe in the step that ends in a hold, also between two steps of its probe interval."""
    from caliper import _dataview
    from caliper.examples import mnist

    batch = [(torch.linspace(-0.4, 1.2, 2 * 28 * 28).reshape(2, 1, 28, 28), torch.tensor([3, 7]))]
    monkeypatch.setattr(mnist, "load_mnist", lambda *_: (batch, batch, None))
    monkeypatch.setattr(mnist, "make_probe", lambda *_: (*batch[0], torch.zeros(128, 3)))
    update = caliper.update

    def update_view(name=None):
        if ctl.n == PAUSE and name == "conv1.filters":          # the first view call of a step
            caliper.pause()
        return update(name)

    monkeypatch.setattr(caliper, "update", update_view)
    name = "robust.natural"

    async def go():
        # An error of the training ends the waits of the viewer.
        async with Viewer(server, caps=CAPS + [w.CAP_TIMELINES]) as v, asyncio.TaskGroup() as tasks:
            training = tasks.create_task(asyncio.to_thread(mnist.main, [
                "--mode", "app", "--device", "cpu", "--seed", "1", "--steps", str(STEPS),
                "--probe-every", "100", "--wait", "inf",
            ]))
            try:
                held = await v.state(lambda m: m.run["state"] == "paused")
                assert held.run["step"] == PAUSE
                await v.send(w.Subscribe(1, name, 1))
                kept = await v.expect(w.Series, lambda m: m.view == name)
                assert kept.stamps.array()[:, 0].tolist() == [0, 1, PAUSE]
                assert (await v.control("step", count=1)).status == "ok"
                held = await v.state(lambda m: m.run["state"] == "paused" and m.run["step"] > PAUSE)
                assert held.run["step"] == PAUSE + 1
                assert _newest(v, held) == {name: PAUSE + 1}
            finally:
                ctl._release()
                assert await training == 0

    try:
        run(go())
    finally:
        _dataview.REGISTRY.clear()


def test_an_update_that_raises_is_not_counted(server, ctl):
    """The count is the number of finished updates, thus an update that raises leaves it as it is."""
    class Fails(torch.optim.Optimizer):
        fail = True

        def step(self, closure=None):
            if self.fail:
                raise ArithmeticError("no update")

    model = torch.nn.Linear(4, 1)
    optimizer = Fails(model.parameters(), {"lr": 0.01})
    with caliper.watch(model, optimizer, activations=False, groups=False, scene=False):
        model(torch.ones(2, 4)).sum().backward()
        with pytest.raises(ArithmeticError):
            optimizer.step()
        assert ctl.n == 0
        optimizer.fail = False
        optimizer.step()
        assert ctl.n == 1
