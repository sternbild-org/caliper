"""The waiting requests of the evaluation service. Each key, and the request without a key, has one place in the queue."""
from __future__ import annotations

import numpy as np
import pytest
import torch
import torch.nn as nn
from watch_eval_cases import (
    _eval_request,
    _keyed,
    _RecordingClassifier,
    _scores_request,
)
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _controls as C
from caliper import _interpret_protocol as protocol
from caliper import _publish
from caliper import _watch_eval as WE


def test_coalescing_runs_once_on_newest_and_replies_to_all(eval_env):
    calls = []

    class ArgmaxNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.fc = nn.Linear(10, 10, bias=False)
            with torch.no_grad():
                self.fc.weight.copy_(torch.eye(10))

        def forward(self, x):
            calls.append(x.detach().clone())
            return self.fc(x)

    model = ArgmaxNet()
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        assert svc is not None
        assert len(handle) == 3  # inference capabilities + programs + interventions only

        replies = []
        acked = []
        for idx in range(10):
            x = torch.zeros(1, 10)
            x[0, idx] = 5.0
            status, res = svc.submit(
                _eval_request(x),
                lambda st, payload, err, i=idx: replies.append((i, st, payload, err)),
                acknowledge=lambda i=idx: acked.append(i),
            )
            assert status == "queued" and res is None
        assert acked == list(range(10))
        assert svc.pending is True

        assert svc.step(7) == 1
        assert svc.pending is False
        assert len(calls) == 1
        assert calls[0][0, 9].item() == 5.0
        assert len(replies) == 10
        for idx, st, payload, err in replies:
            assert st == "ok" and err is None
            assert payload["prediction"] == 9
            assert payload["step"] is None  # controls.state == RUN_NONE before first checkpoint
    finally:
        handle.remove()
    assert eval_env.eval_service is None


def test_waiter_cap_closed_refusal_and_shape_error_recovery(eval_env):
    model = nn.Sequential(nn.Linear(4, 3))
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        good_req = _eval_request(torch.ones(1, 4))
        bad_req = _eval_request(torch.ones(1, 7))

        # Shape mismatch returns interpret.bad_request and leaves service healthy.
        err_replies = []
        svc.submit(bad_req, lambda *args: err_replies.append(args))
        svc.step(1)
        assert err_replies[0][0] == "error"
        assert err_replies[0][2]["code"] == "interpret.bad_request"

        ok_replies = []
        svc.submit(good_req, lambda *args: ok_replies.append(args))
        svc.step(2)
        assert ok_replies[0][0] == "ok"

        # Fill waiter cap (256), 257th raises Refused(INTERPRET_BUSY).
        cap_replies = []
        for _ in range(WE.EVAL_WAITERS_MAX):
            svc.submit(good_req, lambda *args: cap_replies.append(args))
        with pytest.raises(protocol.Refused) as exc_info:
            svc.submit(good_req, lambda *args: cap_replies.append(args))
        assert exc_info.value.code == "interpret.busy"

        # Closing fails waiting requests with interpret.closed and rejects new submissions.
        handle.remove()
        assert len(cap_replies) == WE.EVAL_WAITERS_MAX
        assert all(r[0] == "error" and r[2]["code"] == "interpret.closed" for r in cap_replies)
        with pytest.raises(protocol.Refused) as closed_exc:
            svc.submit(good_req, lambda *args: None)
        assert closed_exc.value.code == "interpret.closed"
    finally:
        handle.remove()


def test_two_waiting_keys_are_served_at_one_checkpoint_with_one_step(eval_env):
    torch.manual_seed(13)
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        svc = eval_env.eval_service
        scan, land = torch.rand(2, 4), torch.rand(3, 4)
        replies = {}
        svc.submit(_keyed(scan, "scan", 1), lambda *a: replies.setdefault("scan", []).append(a))
        svc.submit(_keyed(land, "landscape", 2), lambda *a: replies.setdefault("landscape", []).append(a))
        assert svc.step(12) == 2
        # Both keys are served at this checkpoint, in the order in which they began to wait.
        assert [tuple(b.shape) for b in model.batches] == [(2, 4), (3, 4)]
        (scan_reply,), (land_reply,) = replies["scan"], replies["landscape"]
        assert scan_reply[0] == land_reply[0] == "ok"
        assert scan_reply[1]["step"] == land_reply[1]["step"] == 12
        assert scan_reply[1]["sources"] == ["eval.reply.scan"] and scan_reply[1]["tag"] == 1
        assert land_reply[1]["sources"] == ["eval.reply.landscape"] and land_reply[1]["tag"] == 2
        a, b = _publish._TENSORS["eval.reply.scan"], _publish._TENSORS["eval.reply.landscape"]
        assert a.shape == (2, 5) and b.shape == (3, 5)
        assert torch.all(a[:, :2] == torch.tensor([1.0, 12.0])) and torch.all(b[:, :2] == torch.tensor([2.0, 12.0]))
        with torch.no_grad():
            np.testing.assert_allclose(a[:, 2:].numpy(), torch.log_softmax(model.head(scan), 1).numpy(), rtol=0, atol=1e-6)
            np.testing.assert_allclose(b[:, 2:].numpy(), torch.log_softmax(model.head(land), 1).numpy(), rtol=0, atol=1e-6)
        assert "eval.reply" not in _publish._TENSORS
        assert svc.pending is False and svc.step(13) == 0
    finally:
        handle.remove()


def test_newer_request_replaces_the_waiting_request_of_its_own_key_only(eval_env):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        first, other, newer = torch.full((1, 4), 1.0), torch.full((2, 4), 2.0), torch.full((3, 4), 3.0)
        replies = []
        svc.submit(_keyed(first, "a", 1), lambda *r: replies.append(("a1",) + r))
        svc.submit(_keyed(other, "b", 2), lambda *r: replies.append(("b1",) + r))
        svc.submit(_keyed(newer, "a", 3), lambda *r: replies.append(("a2",) + r))
        assert svc.step(5) == 2
        # Key a keeps its place, the first to wait, and evaluates its newest input; key b is untouched.
        assert [b[0, 0].item() for b in model.batches] == [3.0, 2.0]
        tags = {name: (status, result["tag"], result["sources"]) for name, status, result, _ in replies}
        assert tags == {"a1": ("ok", 3, ["eval.reply.a"]), "a2": ("ok", 3, ["eval.reply.a"]),
                        "b1": ("ok", 2, ["eval.reply.b"])}
        assert torch.all(_publish._TENSORS["eval.reply.a"][:, 0] == 3)
        assert torch.all(_publish._TENSORS["eval.reply.b"][:, 0] == 2)
    finally:
        handle.remove()


def test_unkeyed_and_keyed_requests_do_not_replace_each_other(eval_env):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        svc = eval_env.eval_service
        draw, scan = torch.full((1, 4), 1.0), torch.full((2, 4), 2.0)
        replies = []
        # Draw's full form waits beside a keyed scores request: both are served at this checkpoint, at one
        # step, each with its own reply.
        svc.submit(_eval_request(draw), lambda *r: replies.append(("draw",) + r))
        svc.submit(_keyed(scan, "scan", 4), lambda *r: replies.append(("scan",) + r))
        assert svc.step(6) == 2
        results = {name: result for name, status, result, _ in replies if status == "ok"}
        assert set(results) == {"draw", "scan"}
        assert results["draw"]["step"] == results["scan"]["step"] == 6
        assert "eval.input" in results["draw"]["sources"] and "eval.reply.scan" not in results["draw"]["sources"]
        assert results["scan"]["sources"] == ["eval.reply.scan"] and results["scan"]["input_shape"] == [2, 4]
        assert torch.equal(_publish._TENSORS["eval.input"], draw)
        assert "eval.reply" not in _publish._TENSORS

        # Without a key, a scores request is the same requester as the full form, as before keys.
        replies.clear()
        svc.submit(_eval_request(draw), lambda *r: replies.append(("draw",) + r))
        svc.submit(_scores_request(scan, reply="scores", tag=5), lambda *r: replies.append(("scores",) + r))
        assert svc.step(7) == 1
        assert [(name, result["sources"], result["tag"]) for name, _, result, _ in replies] == [
            ("draw", ["eval.reply"], 5), ("scores", ["eval.reply"], 5)]
    finally:
        handle.remove()


def test_waiting_keys_share_the_waiter_bound(eval_env):
    model = nn.Sequential(nn.Linear(4, 3))
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        x = torch.ones(1, 4)
        replies = []
        # The waiters of all keys together keep the bound: a new key and a waiting key are both refused.
        for i in range(WE.EVAL_WAITERS_MAX):
            svc.submit(_keyed(x, f"k{i % 2}", i), lambda *r: replies.append(r))
        for request in (_keyed(x, "late", 0), _keyed(x, "k0", 0), _eval_request(x)):
            with pytest.raises(protocol.Refused) as refused:
                svc.submit(request, lambda *r: replies.append(r))
            assert refused.value.code == "interpret.busy"
        assert svc.step(3) == 2
        assert len(replies) == WE.EVAL_WAITERS_MAX and all(r[0] == "ok" for r in replies)
        newest = {"eval.reply.k0": WE.EVAL_WAITERS_MAX - 2, "eval.reply.k1": WE.EVAL_WAITERS_MAX - 1}
        assert all(r[1]["tag"] == newest[r[1]["sources"][0]] for r in replies)
    finally:
        handle.remove()


def test_waiting_keys_keep_the_bound_of_the_host(eval_env):
    model = nn.Sequential(nn.Linear(4, 3))
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        x = torch.ones(1, 4)
        replies = []
        # RunControls keeps at most this many keys in flight; the library lets no more keys wait.
        for i in range(WE.EVAL_KEYS_MAX):
            svc.submit(_keyed(x, f"k{i}", i), lambda *r: replies.append(r))
        for request in (_keyed(x, "late", 0), _eval_request(x)):     # a new key, and the key without a name
            with pytest.raises(protocol.Refused) as refused:
                svc.submit(request, lambda *r: replies.append(r))
            assert refused.value.code == "interpret.busy"
            assert str(WE.EVAL_KEYS_MAX) in str(refused.value)
        svc.submit(_keyed(x, "k0", 99), lambda *r: replies.append(r))  # a waiting key still takes its newest
        assert svc.step(3) == WE.EVAL_KEYS_MAX
        assert len(replies) == WE.EVAL_KEYS_MAX + 1 and all(r[0] == "ok" for r in replies)
    finally:
        handle.remove()
