"""A subscription that comes after an evaluation gets the last result with the step of that evaluation."""
from __future__ import annotations

import asyncio
import json
import threading

import numpy as np
import pytest
import torch
import torch.nn as nn
import torch.nn.functional as F
from test_net_controls import NATIVE, Viewer, run, until
from watch_eval_cases import (
    EVAL_CAPS,
    _eval_request,
    _keyed,
    _RecordingClassifier,
    _scores_request,
    _serve,
)
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _controls as C
from caliper import _wire as w
from caliper._env_gen import CALIPER_NETIO
from caliper.examples.mnist import MNIST_MEAN, MNIST_STD
from caliper.examples.mnist import Net as MnistNet


def test_scores_reply_reaches_a_late_subscriber_while_paused(eval_env):
    torch.manual_seed(5)
    model = MnistNet()
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    server = caliper._server
    stop = threading.Event()
    progress = threading.Condition()

    def loop():
        while not stop.is_set():
            loss = F.nll_loss(model(torch.randn(4, 1, 28, 28)), torch.randint(0, 10, (4,)))
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            optimizer.step()

    thread = threading.Thread(target=loop, daemon=True)
    fill = (0.0 - MNIST_MEAN[0]) / MNIST_STD[0]
    request = _scores_request(torch.rand(1, 1, 28, 28), reply="scores", tag=530,
                              expand={"occlude": {"size": 6, "stride": 1, "fill": fill}})
    grid = {"dx": [-3, -1.5, 0, 1.5, 3], "dy": [-3, -1.5, 0, 1.5, 3],
            "angles": [-30 + 2 * i for i in range(31)], "fill": fill}
    affine = _scores_request(torch.rand(1, 1, 28, 28), reply="scores", tag=776, expand={"affine": grid})

    async def go():
        async with Viewer(server, EVAL_CAPS) as v:
            thread.start()
            await v.state(lambda m: m.run["state"] == "running")
            assert (await v.control("pause")).status == "ok"
            paused = (await v.state(lambda m: m.run["state"] == "paused")).run["step"]
            await v.send(w.Control(41, "interpret", interpretation=request))
            reply = await v.expect(w.ControlReply, lambda m: m.request_id == 41 and m.status != "queued")
            assert reply.status == "ok", reply.error
            assert reply.result["tag"] == 530 and reply.result["step"] == paused
            assert reply.result["sources"] == ["eval.reply"] and reply.result["input_shape"] == [530, 1, 28, 28]
            views = await v.expect(w.Views, lambda m: "eval.reply" in {e["name"] for e in m.views})
            assert not any(e["name"].startswith("eval.") and e["name"] != "eval.reply" for e in views.views)
            await v.send(w.Subscribe(1, "eval.reply", 301, max_rate=1000.0))
            assert (await v.expect(w.ViewReply, lambda m: m.sub == 1)).error is None
            first = await v.expect(w.Snapshot, lambda m: m.sub == 1)
            snap = first.data.array()
            assert snap.shape == (530, 12)
            assert np.all(snap[:, 0] == 530) and np.all(snap[:, 1] == paused)
            # A longer reply on the same subscription keeps every row.
            await v.send(w.Control(42, "interpret", interpretation=affine))
            reply = await v.expect(w.ControlReply, lambda m: m.request_id == 42 and m.status != "queued")
            assert reply.status == "ok", reply.error
            snap = (await v.expect(w.Snapshot, lambda m: m.sub == 1 and m.seq > first.seq)).data.array()
            assert snap.shape == (776, 12)
            assert np.all(snap[:, 0] == 776) and np.all(snap[:, 1] == paused)
            assert eval_env.n == paused
            assert (await v.control("resume")).status == "ok"

    try:
        run(go())
    finally:
        stop.set()
        eval_env._release()
        if thread.is_alive():
            thread.join()
        handle.remove()


@pytest.mark.parametrize("sender", [
    "python",
    pytest.param("native", marks=pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")),
])
@pytest.mark.parametrize(("state", "expected_step"), [(C.RUN_NONE, None), (C.RUN_RUNNING, 14)])
def test_full_occlusion_first_publication_keeps_the_evaluated_step(
    eval_env, monkeypatch, sender, state, expected_step,
):
    from websockets.asyncio.client import connect

    monkeypatch.setenv(CALIPER_NETIO, "1" if sender == "native" else "0")
    server = caliper.serve(port=0)
    handle = caliper.watch(_RecordingClassifier(4, 3), activations=False, groups=False)
    service = eval_env.eval_service
    with eval_env.lock:
        eval_env.state = state
        eval_env.n = 21
    view = "eval.own1.stroke"
    eval_id = "b" * 32
    ink = torch.zeros((1, 1, 2, 2))
    request = _scores_request(ink, reply="full", key="stroke", eval_id=eval_id,
                              expand={"occlude": {"size": 1, "stride": 1, "fill": 0}})

    async def receive(ws, kind, matches=lambda _: True):
        while True:
            msg = w.decode(await ws.recv())
            assert not isinstance(msg, w.Error), msg
            if isinstance(msg, kind) and matches(msg):
                return msg
            if isinstance(msg, w.Ping):
                await ws.send(w.encode(w.Pong(msg.nonce)))

    async def subscribe(ws, sub):
        await ws.send(w.encode(w.Subscribe(sub, view, sub)))
        reply = await receive(ws, w.ViewReply)
        assert (reply.sub, reply.view, reply.request_id, reply.error) == (sub, view, sub, None)
        with eval_env.cond:
            eval_env.cond.wait_for(lambda: service.pending)

    def check_snapshot(snapshot, sub):
        assert (snapshot.view, snapshot.sub) == (view, sub)
        assert snapshot.stamp is not None
        assert snapshot.stamp.array()[0] == (w.STAMP_ABSENT if expected_step is None else expected_step)
        data = snapshot.data.array().flatten()
        header = json.loads(bytes(data[1:1 + int(data[0])].astype(np.uint8)))
        assert (header["id"], header["step"]) == (eval_id, -1 if expected_step is None else expected_step)
        assert "occlusion" in dict(header["views"])

    async def go():
        async with connect(server.stream_url, max_size=None, compression=None, ping_interval=None,
                           open_timeout=None, close_timeout=None) as ws:
            caps = EVAL_CAPS + [w.CAP_EVAL_FULL_OCCLUDE, w.CAP_TIMELINES]
            await ws.send(w.encode(w.Hello("viewer", caps, {"name": "test", "version": "0"})))
            welcome = await receive(ws, w.Welcome)
            assert w.CAP_EVAL_FULL_OCCLUDE in welcome.capabilities
            await receive(ws, w.Views, lambda msg: msg.session is not None)

            # An ordinary result offers the lane before the first combined result exists.
            _serve(service, _scores_request(ink, reply="full", key="stroke", eval_id="a" * 32), 21)
            await receive(ws, w.Views, lambda msg: any(entry["name"] == view for entry in msg.views))
            await subscribe(ws, 1)
            await ws.send(w.encode(w.Control(3, "interpret", interpretation=request)))
            queued = await receive(ws, w.ControlReply)
            assert (queued.request_id, queued.status) == (3, "queued"), queued
            assert service.step(14) == 1

            first = reply = None
            while first is None or reply is None:
                msg = await receive(ws, (w.Snapshot, w.ControlReply))
                if isinstance(msg, w.Snapshot):
                    first = msg
                else:
                    reply = msg
                    assert (reply.request_id, reply.status) == (3, "ok"), reply
                    assert (reply.result["eval_id"], reply.result["step"]) == (eval_id, expected_step)
            check_snapshot(first, 1)

            with eval_env.lock:
                eval_env.n = 37
            await subscribe(ws, 2)
            assert service.step(37) == 0
            replay = await receive(ws, w.Snapshot, lambda msg: msg.sub == 2)
            check_snapshot(replay, 2)
            assert replay.seq > first.seq
            np.testing.assert_array_equal(replay.data.array(), first.data.array())

    try:
        asyncio.run(go())
    finally:
        handle.remove()


@pytest.mark.parametrize("evaluated_step", [0, 14, None])
def test_late_eval_reply_keeps_its_wire_step(eval_env, evaluated_step):
    server = caliper.serve(port=0)
    handle = caliper.watch(nn.Sequential(nn.Linear(4, 3)), activations=False, groups=False)
    service = eval_env.eval_service
    view = "eval.reply.cached"
    x = torch.ones(1, 4)
    with eval_env.lock:
        eval_env.state = C.RUN_RUNNING
        eval_env.n = -1 if evaluated_step is None else evaluated_step

    async def go():
        async with Viewer(server, EVAL_CAPS + [w.CAP_TIMELINES]) as viewer:
            async def evaluate(request_id, tag, step):
                await viewer.send(w.Control(request_id, "interpret", interpretation=_keyed(x, "cached", tag)))
                await viewer.expect(w.ControlReply, lambda m: m.request_id == request_id and m.status == "queued")
                await until(eval_env.cond, lambda: service.pending)
                assert service.step(eval_env.n) == 1
                reply = await viewer.expect(w.ControlReply, lambda m: m.request_id == request_id)
                assert reply.status == "ok", reply.error
                assert reply.result["step"] == step

            async def check_snapshot(tag, step):
                snapshot = await viewer.expect(w.Snapshot, lambda m: m.sub == 1)
                assert snapshot.stamp is not None
                assert snapshot.stamp.array()[0] == (w.STAMP_ABSENT if step is None else step)
                assert snapshot.data.array()[0, :2].tolist() == [tag, -1 if step is None else step]

            await evaluate(1, 101, evaluated_step)
            await viewer.expect(w.Views, lambda m: any(e["name"] == view for e in m.views))

            caliper.step(21)
            await viewer.send(w.Subscribe(1, view, 301, max_rate=1000.0))
            assert (await viewer.expect(w.ViewReply, lambda m: m.sub == 1)).error is None
            await until(eval_env.cond, lambda: service.pending)
            assert service.step(eval_env.n) == 0
            await check_snapshot(101, evaluated_step)

            await evaluate(2, 102, 21)
            await check_snapshot(102, 21)

    try:
        run(go())
    finally:
        handle.remove()


def test_full_eval_snapshots_are_replayed_only_by_the_service(eval_env):
    server = caliper.serve(port=0)
    handle = caliper.watch(nn.Sequential(nn.Linear(4, 3)), activations=False, groups=False)
    service = eval_env.eval_service
    view = "eval.output"
    x = torch.ones(1, 4)
    with eval_env.lock:
        eval_env.state = C.RUN_RUNNING

    def evaluate(tensor, step):
        replies = []
        service.submit(_eval_request(tensor), lambda *reply: replies.append(reply))
        assert service.step(step) == 1
        assert replies[0][0] == "ok", replies

    async def subscribe(viewer):
        await viewer.send(w.Subscribe(1, view, 301))
        assert (await viewer.expect(w.ViewReply, lambda m: m.sub == 1)).error is None

    async def go():
        async with Viewer(server, EVAL_CAPS) as viewer:
            evaluate(x, 4)
            await viewer.expect(w.Views, lambda m: any(entry["name"] == view for entry in m.views))
            await subscribe(viewer)
            await until(eval_env.cond, lambda: service.pending)
            assert service.step(5) == 0
            cached = await viewer.expect(w.Snapshot, lambda m: m.sub == 1)
            assert not server.ring.views[view].retained

            evaluate(x + 1, 6)
            await viewer.expect(w.Snapshot, lambda m: m.sub == 1 and m.seq > cached.seq)

        service.close()
        async with Viewer(server, EVAL_CAPS) as viewer:
            await subscribe(viewer)
            # The server offers the retained snapshot of the view in the handler that queues the
            # subscription reply, and the closed service replays nothing. Thus a view without a
            # retained snapshot sends no snapshot to the new subscription.
            with server.ring.lock:
                assert not server.ring.views[view].retained

    try:
        run(go())
    finally:
        handle.remove()


def test_keyed_replies_reach_late_subscribers_of_each_view_while_paused(eval_env):
    torch.manual_seed(5)
    model = MnistNet()
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    server = caliper._server
    stop = threading.Event()
    progress = threading.Condition()

    def loop():
        while not stop.is_set():
            loss = F.nll_loss(model(torch.randn(4, 1, 28, 28)), torch.randint(0, 10, (4,)))
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            optimizer.step()

    thread = threading.Thread(target=loop, daemon=True)
    fill = (0.0 - MNIST_MEAN[0]) / MNIST_STD[0]
    scan = _keyed(torch.rand(1, 1, 28, 28), "scan", 530, expand={"occlude": {"size": 6, "stride": 1, "fill": fill}})
    grid = {"dx": [-3, -1.5, 0, 1.5, 3], "dy": [-3, -1.5, 0, 1.5, 3],
            "angles": [-30 + 2 * i for i in range(31)], "fill": fill}
    land = _keyed(torch.rand(1, 1, 28, 28), "landscape", 776, expand={"affine": grid})
    names = {"eval.reply.scan": (530, 41), "eval.reply.landscape": (776, 42)}

    async def go():
        async with Viewer(server, EVAL_CAPS) as v:
            thread.start()
            await v.state(lambda m: m.run["state"] == "running")
            assert (await v.control("pause")).status == "ok"
            paused = (await v.state(lambda m: m.run["state"] == "paused")).run["step"]
            await v.send(w.Control(41, "interpret", interpretation=scan))
            await v.send(w.Control(42, "interpret", interpretation=land))
            replies = {}
            while len(replies) < 2:
                reply = await v.expect(w.ControlReply, lambda m: m.request_id in (41, 42) and m.status != "queued")
                replies[reply.request_id] = reply
            for name, (tag, rid) in names.items():
                assert replies[rid].status == "ok", replies[rid].error
                assert replies[rid].result["tag"] == tag and replies[rid].result["step"] == paused
                assert replies[rid].result["sources"] == [name]
            views = await v.expect(w.Views, lambda m: set(names) <= {e["name"] for e in m.views})
            assert "eval.reply" not in {e["name"] for e in views.views}
            # Both replies came before these subscriptions: each view keeps its own last reply.
            for sub, name in enumerate(names, start=1):
                await v.send(w.Subscribe(sub, name, 301, max_rate=1000.0))
                assert (await v.expect(w.ViewReply, lambda m, s=sub: m.sub == s)).error is None
            for sub, (name, (tag, _)) in enumerate(names.items(), start=1):
                snap = (await v.expect(w.Snapshot, lambda m, s=sub: m.sub == s)).data.array()
                assert snap.shape == (tag, 12)
                assert np.all(snap[:, 0] == tag) and np.all(snap[:, 1] == paused)
            assert (await v.control("resume")).status == "ok"

    try:
        run(go())
    finally:
        stop.set()
        eval_env._release()
        if thread.is_alive():
            thread.join()
        handle.remove()
