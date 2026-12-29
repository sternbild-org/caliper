"""Evaluations at the checkpoint before an optimizer step, and the pace of caliper.watch that holds it."""
from __future__ import annotations

import asyncio
import queue
import threading

import numpy as np
import pytest
import torch
import torch.nn.functional as F
from run_thread import RunThread
from test_net_controls import Viewer, run
from watch_eval_cases import EVAL_CAPS, _RecordingClassifier, _scores_request
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _programs, _publish
from caliper import _wire as w


def test_a_training_loop_answers_a_scores_request_before_its_next_update(eval_env):
    torch.manual_seed(5)
    model = _RecordingClassifier(4, 3)
    optimizer = torch.optim.SGD(model.parameters(), lr=0.5)
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    turns = queue.SimpleQueue()                             # one item lets the loop make one update, None ends it
    updated = queue.SimpleQueue()                           # the step of each complete update
    expected = {}                                           # step -> the scores of the weights after this number of updates
    x, target = torch.rand(1, 4), torch.tensor([2])

    def loop():
        step = 0
        while turns.get():
            with torch.no_grad():
                expected[step] = torch.log_softmax(model.head(x), 1)
            optimizer.zero_grad(set_to_none=True)
            F.cross_entropy(model(x), target).backward()
            optimizer.step()
            step += 1
            updated.put(step)

    thread = RunThread(loop, lambda: updated.put(None))

    async def go():
        async with Viewer(caliper._server, EVAL_CAPS) as v:
            thread.start()
            turns.put(True)
            await v.state(lambda m: m.run["state"] == "running")
            for tag, step in ((1, 1), (2, 2)):
                assert await asyncio.to_thread(updated.get) == step
                request = _scores_request(x, reply="scores", tag=tag)
                await v.send(w.Control(40 + tag, "interpret", interpretation=request))
                # The run has the request before it begins the next step.
                await v.expect(w.ControlReply, lambda m: m.request_id == 40 + tag and m.status == "queued")
                turns.put(True)
                reply = await v.expect(w.ControlReply, lambda m: m.request_id == 40 + tag)
                assert reply.status == "ok", reply.error
                assert reply.result["tag"] == tag and reply.result["step"] == step
                scores = _publish._TENSORS["eval.reply"][:, 2:]
                np.testing.assert_allclose(scores.numpy(), expected[step].numpy(), rtol=0, atol=1e-6)
            assert {m.run["state"] for m in v.seen if isinstance(m, w.Controls)} <= {"none", "running"}

    try:
        run(go())
        assert not torch.allclose(expected[1], expected[2], atol=1e-3)
    finally:
        turns.put(None)
        handle.remove()
        thread.join()


def test_a_watch_that_fails_to_serve_leaves_no_pace(eval_env, monkeypatch):
    # caliper.watch(pace=) gives the cadence its pace only once the watch stands: a stream server that
    # does not start leaves the cadence without a pace.
    model = _RecordingClassifier(4, 2)
    optimizer = torch.optim.SGD(model.parameters(), lr=0.1)

    def no_server(*args, **kwargs):
        raise RuntimeError("no port")

    monkeypatch.setattr(caliper, "serve", no_server)
    with pytest.raises(RuntimeError, match="no port"):
        caliper.watch(model, optimizer, activations=False, groups=False, scene=False, pace=0.5)
    assert _programs._CAD.pace == 0.0


def test_pace_hold_serves_a_request_before_the_weights_change(eval_env, monkeypatch):
    model = _RecordingClassifier(4, 2)
    optimizer = torch.optim.SGD(model.parameters(), lr=0.1)
    with pytest.raises(ValueError):
        caliper.watch(model, optimizer, activations=False, groups=False, scene=False, pace=-1.0)
    with pytest.raises(ValueError):
        caliper.watch(model, activations=False, groups=False, pace=1.0)
    # The hold outlasts every wait of this test; removing the watch ends it.
    handle = caliper.watch(model, optimizer, activations=False, groups=False, scene=False, pace=3600.0)
    assert _programs._CAD.pace == 3600.0               # the cadence's base step time
    stepped = threading.Event()
    entered = threading.Event()
    done = threading.Event()
    hold = eval_env.hold

    def announce_hold(*args, **kwargs):
        entered.set()
        return hold(*args, **kwargs)

    monkeypatch.setattr(eval_env, "hold", announce_hold)
    weight = model.head.weight.detach().clone()

    def one_step():
        model(torch.ones(1, 4)).sum().backward()
        optimizer.step()
        stepped.set()

    def wake():
        entered.set()
        done.set()

    thread = RunThread(one_step, wake)
    try:
        thread.start()
        entered.wait()
        assert eval_env.n == 0                          # no update is finished while the checkpoint holds
        replies = []
        eval_env.eval_service.submit(_scores_request(torch.ones(1, 4), reply="scores", tag=3),
                                     lambda *a: (replies.append(a), done.set()))
        with eval_env.lock:
            eval_env._update_busy()
            eval_env.cond.notify_all()
        done.wait()
        assert replies[0][0] == "ok" and replies[0][1]["step"] == 0 and replies[0][1]["tag"] == 3
        assert not stepped.is_set() and torch.equal(model.head.weight.detach(), weight)
        # A new rate set during the hold does not reach the optimizer once the watch is removed.
        handle._run.lr.set(0.5)
    finally:
        handle.remove()
        thread.join()
    assert stepped.is_set()
    assert _programs._CAD.pace == 0.0
    assert optimizer.param_groups[0]["lr"] == 0.1
