"""The reply view of each key: its name, its room among the views of the session and its publication at a checkpoint."""
from __future__ import annotations

import pytest
import torch
import torch.nn as nn
from test_dataview import FakeTransport
from test_net_controls import Viewer, run
from watch_eval_cases import EVAL_CAPS, _keyed, _RecordingClassifier, _scores_request
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _interpret_protocol as protocol
from caliper import _publish
from caliper import _wire as w


def test_keys_of_one_checkpoint_publish_after_every_forward_pass_in_one_batch(eval_env):
    publications = []

    class Watcher(_RecordingClassifier):
        def forward(self, x):
            # What a reader can see while this checkpoint still evaluates.
            publications.append(sorted(n for n in _publish._TENSORS if n.startswith("eval.reply")))
            return super().forward(x)

    model = Watcher(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    server = caliper._server or caliper.serve(port=0)
    batches = []

    async def go():
        async with Viewer(server, EVAL_CAPS):
            ring = caliper._routes[0].ring
            outer = ring.immediate_publish

            def counted(*args, **kwargs):
                if getattr(ring._immediate, "depth", 0) == 0:
                    batches.append(sorted(n for n in ring.views if n.startswith("eval.reply")))
                return outer(*args, **kwargs)

            ring.immediate_publish = counted
            try:
                svc = eval_env.eval_service
                replies = []
                svc.submit(_keyed(torch.rand(1, 4), "a", 1), lambda *r: replies.append(r))
                svc.submit(_keyed(torch.rand(2, 4), "b", 2), lambda *r: replies.append(r))
                assert svc.step(3) == 2
                assert [r[0] for r in replies] == ["ok", "ok"]
                assert {"eval.reply.a", "eval.reply.b"} <= set(_publish._TENSORS) & set(ring.views)
            finally:
                ring.immediate_publish = outer

    try:
        run(go())
    finally:
        handle.remove()
    # Neither key's reply is published while the other key's forward pass runs.
    assert publications == [[], []]
    # Both reply views go out in one immediate batch, after both passes.
    assert batches == [[]]


def test_a_new_key_past_the_view_limit_is_refused_and_harms_no_view_or_key(eval_env):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    server = caliper._server or caliper.serve(port=0)
    x = torch.rand(1, 4)

    async def go():
        async with Viewer(server, EVAL_CAPS):
            ring = caliper._routes[0].ring
            svc = eval_env.eval_service
            replies = []
            svc.submit(_keyed(x, "first", 1), lambda *r: replies.append(r))
            assert svc.step(1) == 1 and replies[-1][0] == "ok"
            assert "eval.reply.first" in ring.views
            # Other views fill the session until one view is left of the limit (wire_max_views).
            for i in range(w.MAX_VIEWS - len(ring.views) - 1):
                caliper.show(torch.zeros(2), f"filler.{i}", rate=0)
            assert len(ring.views) == w.MAX_VIEWS - 1
            replies.clear()
            # A new key that waits takes the last view; the next new key is refused at once and plainly.
            svc.submit(_keyed(x, "last", 2), lambda *r: replies.append(("last",) + r))
            with pytest.raises(protocol.Refused) as refused:
                svc.submit(_keyed(x, "over", 3), lambda *r: replies.append(("over",) + r))
            assert refused.value.code == "interpret.refused"
            assert str(w.MAX_VIEWS) in str(refused.value) and "wire_max_views" in str(refused.value)
            assert "eval.reply.over" in str(refused.value)
            # A key with its view, the waiting key and a request without a key are not harmed.
            svc.submit(_keyed(x, "first", 4), lambda *r: replies.append(("first",) + r))
            svc.submit(_scores_request(x, reply="scores", tag=6), lambda *r: replies.append(("unkeyed",) + r))
            assert svc.step(2) == 3
            assert sorted((name, status) for name, status, *_ in replies) == [
                ("first", "ok"), ("last", "ok"), ("unkeyed", "ok")]
            assert {"eval.reply.first", "eval.reply.last"} <= set(ring.views)
            assert "eval.reply.over" not in ring.views
            # Once the limit is reached, a new key is refused at once while no key waits.
            with pytest.raises(protocol.Refused) as again:
                svc.submit(_keyed(x, "over", 5), lambda *r: None)
            assert again.value.code == "interpret.refused"

    try:
        run(go())
    finally:
        handle.remove()


def test_a_failed_publication_is_the_error_reply_of_its_key_only(eval_env, monkeypatch):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        publish_many = _publish._publish_many

        def refuse_bad(values):
            if "eval.reply.bad" in values:
                raise ValueError("publication 'eval.reply.bad' conflicts with a model tensor")
            return publish_many(values)

        monkeypatch.setattr(_publish, "_publish_many", refuse_bad)
        replies = {}
        svc.submit(_keyed(torch.rand(1, 4), "bad", 1), lambda *r: replies.setdefault("bad", r))
        svc.submit(_keyed(torch.rand(1, 4), "good", 2), lambda *r: replies.setdefault("good", r))
        # The publication follows every forward pass of the checkpoint; its failure is a reply, not a fault
        # of the run thread, as when each evaluation published inside its own request.
        assert svc.step(4) == 2
        assert replies["bad"][0] == "error" and "conflicts" in replies["bad"][2]["message"]
        assert replies["good"][0] == "ok" and replies["good"][1]["tag"] == 2
        assert "eval.reply.good" in _publish._TENSORS and "eval.reply.bad" not in _publish._TENSORS
    finally:
        handle.remove()


def test_a_waiting_key_whose_view_lost_its_room_is_refused_at_the_checkpoint(eval_env):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    server = caliper._server or caliper.serve(port=0)
    x = torch.rand(1, 4)

    async def go():
        async with Viewer(server, EVAL_CAPS):
            ring = caliper._routes[0].ring
            svc = eval_env.eval_service
            for i in range(w.MAX_VIEWS - len(ring.views) - 1):
                caliper.show(torch.zeros(2), f"filler.{i}", rate=0)
            replies = []
            svc.submit(_keyed(x, "late", 1), lambda *r: replies.append(r))
            # Another view takes the last room while the key waits: the key is refused, and no pass runs.
            caliper.show(torch.zeros(2), "filler.last", rate=0)
            assert len(ring.views) == w.MAX_VIEWS
            passes = len(model.batches)
            assert svc.step(1) == 1
            assert replies[0][0] == "error" and replies[0][2]["code"] == "interpret.refused"
            assert "wire_max_views" in replies[0][2]["message"]
            assert len(model.batches) == passes and "eval.reply.late" not in ring.views

    try:
        run(go())
    finally:
        handle.remove()


@pytest.mark.parametrize("point", ["model_name", "subscriptions", "enter_batch", "leave_batch"])
def test_a_failure_of_the_publish_step_is_the_error_reply_of_every_key(eval_env, monkeypatch, point):
    from contextlib import contextmanager
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    server = caliper._server or caliper.serve(port=0)
    replies = []

    async def go():
        async with Viewer(server, EVAL_CAPS):
            ring = caliper._routes[0].ring
            outer = ring.immediate_publish
            if point == "model_name":
                monkeypatch.setattr(_publish, "_model_name",
                                    lambda *a: (_ for _ in ()).throw(RuntimeError("the model changed")))
            elif point == "subscriptions":
                monkeypatch.setattr(ring, "snapshot_subscriptions",
                                    lambda names: (_ for _ in ()).throw(RuntimeError("the ring closed")))
            else:
                @contextmanager
                def failing(*args, **kwargs):
                    if point == "enter_batch":
                        raise RuntimeError("the batch did not open")
                    with outer(*args, **kwargs):
                        yield
                    raise RuntimeError("the batch did not close")
                monkeypatch.setattr(ring, "immediate_publish", failing)
            svc = eval_env.eval_service
            svc.submit(_keyed(torch.rand(1, 4), "a", 1), lambda *r: replies.append(("a",) + r))
            svc.submit(_keyed(torch.rand(1, 4), "b", 2), lambda *r: replies.append(("b",) + r))
            # The failure reaches no caller as an exception of the run thread: every key gets an error reply.
            assert svc.step(3) == 2
            assert svc.pending is False

    try:
        run(go())
    finally:
        handle.remove()
    assert sorted(name for name, *_ in replies) == ["a", "b"]
    assert all(status == "error" and err["code"] == "interpret.bad_request" for _, status, _, err in replies)


def test_a_key_whose_view_name_is_taken_is_refused(eval_env):
    class Named(nn.Module):
        def __init__(self):
            super().__init__()
            self.reply = nn.Linear(4, 3)                 # its activation view is eval.reply.act

        def forward(self, x):
            return self.reply(x)

    handle = caliper.watch(Named(), activations=False, groups=False)
    server = caliper._server or caliper.serve(port=0)
    x = torch.ones(1, 4)

    async def go():
        async with Viewer(server, EVAL_CAPS):
            ring = caliper._routes[0].ring
            svc = eval_env.eval_service
            caliper.show(torch.zeros(2), "eval.reply.other", rate=0)
            assert "eval.reply.other" in ring.views
            for key, owner in (("act", "eval.reply.act"), ("other", "eval.reply.other")):
                with pytest.raises(protocol.Refused) as refused:
                    svc.submit(_keyed(x, key, 1), lambda *r: None)
                assert refused.value.code == "interpret.refused"
                assert owner in str(refused.value) and "already" in str(refused.value)
            # The reply view of a key is its own: the next request of that key is not a collision.
            replies = []
            svc.submit(_keyed(x, "mine", 2), lambda *r: replies.append(r))
            assert svc.step(1) == 1 and replies[-1][0] == "ok"
            svc.submit(_keyed(x, "mine", 3), lambda *r: replies.append(r))
            assert svc.step(2) == 1 and replies[-1][0] == "ok" and replies[-1][1]["tag"] == 3

    try:
        run(go())
    finally:
        handle.remove()


def test_a_new_watch_keeps_the_reply_views_of_the_keys_that_answered_before(eval_env):
    server = caliper._server or caliper.serve(port=0)
    x = torch.ones(1, 4)

    async def go():
        async with Viewer(server, EVAL_CAPS):
            for watch_number in (1, 2):                  # a notebook runs caliper.watch again
                handle = caliper.watch(nn.Sequential(nn.Linear(4, 3)), activations=False, groups=False)
                try:
                    svc = eval_env.eval_service
                    replies = []
                    svc.submit(_keyed(x, "a", watch_number), lambda *r: replies.append(r))
                    assert svc.step(watch_number) == 1
                    assert replies[0][0] == "ok", (watch_number, replies[0])
                    assert replies[0][1]["sources"] == ["eval.reply.a"] and replies[0][1]["tag"] == watch_number
                finally:
                    handle.remove()
            assert "eval.reply.a" in caliper._routes[0].ring.views

    run(go())


def test_a_keyed_request_on_a_route_without_wire_views_is_served(eval_env):
    # A session or window route keeps its own snapshot ring, which the wire's view limit does not bound.
    route = caliper._attach_transport(FakeTransport(), rate=0)
    handle = caliper.watch(nn.Sequential(nn.Linear(4, 3)), activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        replies = []
        svc.submit(_keyed(torch.ones(1, 4), "scan", 7), lambda *r: replies.append(r))
        assert svc.step(1) == 1
        assert replies[0][0] == "ok" and replies[0][1]["sources"] == ["eval.reply.scan"]
    finally:
        handle.remove()
        route.close()
