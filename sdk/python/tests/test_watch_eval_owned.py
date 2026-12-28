"""The frame and the storage of an evaluation with an ID, which one key owns."""
from __future__ import annotations

import json
import math

import pytest
import torch
from watch_eval_cases import _RecordingClassifier, _scores_request, _serve
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _controls as C
from caliper import _publish


def test_owned_full_evaluations_keep_identity_across_replacement_and_lanes(eval_env):
    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        svc = eval_env.eval_service
        ink = torch.tensor([[0.0, -1.0, 0.5, 2.0]])
        old_id, new_id, morph_id = ("0" * 31 + digit for digit in ("1", "2", "3"))
        replies = {}
        for label, key, identity in (("old", "stroke", old_id), ("morph", "morph", morph_id),
                                     ("new", "stroke", new_id)):
            request = _scores_request(ink, reply="full", key=key, eval_id=identity)
            svc.submit(request, lambda *value, label=label: replies.setdefault(label, []).append(value))

        assert len(replies["old"]) == 1
        assert replies["old"][0][0] == "error"
        assert replies["old"][0][1] is None
        assert svc.step(20) == 2
        # Equal input and step leave the two ownership lanes and IDs distinct.
        assert all(torch.equal(batch, ink) for batch in model.batches)
        for label, key, identity in (("new", "stroke", new_id), ("morph", "morph", morph_id)):
            (status, result, error), = replies[label]
            view = f"eval.owned.{key}"
            single = f"eval.own1.{key}"
            assert (status, error, result["eval_id"], result["sources"]) == ("ok", None, identity, [view, single])
            frame = _publish._TENSORS[view].flatten()
            assert torch.equal(frame, _publish._TENSORS[single].flatten())
            length = int(frame[0])
            header = json.loads(bytes(frame[1:1 + length].to(torch.uint8).tolist()))
            assert header["id"] == identity and header["step"] == 20
            offset = 1 + length
            views = {}
            for name, shape in header["views"]:
                end = offset + math.prod(shape)
                views[name] = frame[offset:end].reshape(shape)
                offset = end
            assert torch.equal(views["input"], ink)
            assert torch.equal(views["classification"][0, 1:5], ink[0])
            assert torch.equal(views["head.act"], views["output"])
        assert not any(name.startswith("eval.single.") or name == "eval.classification"
                       for name in _publish._TENSORS)

        evidence_id = "0" * 31 + "4"
        evidence = _serve(svc, _scores_request(ink, reply="scores", key="evidence", tag=15,
                                              eval_id=evidence_id, parent_eval_id=new_id), 20)
        assert evidence["sources"] == ["eval.owned.evidence"]
        frame = _publish._TENSORS["eval.owned.evidence"].flatten()
        length = int(frame[0])
        header = json.loads(bytes(frame[1:1 + length].to(torch.uint8).tolist()))
        assert (header["id"], header["parent"], header["single"]) == (evidence_id, new_id, False)
        assert header["views"] == [["reply", [1, 5]]]
        assert frame[1 + length:3 + length].tolist() == [15.0, 20.0]

        single = _publish._TENSORS["eval.own1.stroke"].clone()
        batch_id = "0" * 31 + "5"
        batch = _serve(svc, _scores_request(ink.repeat(2, 1), reply="full", key="stroke", eval_id=batch_id), 20)
        assert batch["sources"] == ["eval.owned.stroke"]
        assert torch.equal(single, _publish._TENSORS["eval.own1.stroke"])
        assert not torch.equal(single, _publish._TENSORS["eval.owned.stroke"])
    finally:
        handle.remove()


@pytest.mark.parametrize(("state", "step", "expected_step"), [
    (C.RUN_RUNNING, 0, 0), (C.RUN_FINISHED, 19, 19), (C.RUN_NONE, 0, None),
])
def test_owned_full_occlusion_packs_one_frame_at_the_checkpoint(eval_env, state, step, expected_step):
    model = _RecordingClassifier(4, 10)
    model.train()
    model.head.eval()
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = state
        svc = eval_env.eval_service
        ink = torch.tensor([[[[-1.0, 0.5], [2.0, 3.0]]]])
        fill, tag = -0.25, 29
        expand = {"occlude": {"size": 1, "stride": 1, "fill": fill}}
        options = {"reply": "full", "tag": tag, "expand": expand, "key": "stroke", "eval_id": "a" * 32}
        rng = torch.random.get_rng_state()
        flags = [m.training for m in model.modules()]
        parameters = [p.detach().clone() for p in model.parameters()]
        hooks = len(model.head._forward_hooks)
        result = _serve(svc, _scores_request(ink, **options), step)
        assert torch.equal(torch.random.get_rng_state(), rng)
        assert [m.training for m in model.modules()] == flags
        assert all(torch.equal(before, after) for before, after in zip(parameters, model.parameters()))
        assert model.head_hooks == [hooks + 1, hooks]

        expected = ink.repeat(5, 1, 1, 1)
        for index in range(4):
            expected[index + 1, 0, index // 2, index % 2] = fill
        assert len(model.batches) == 2
        assert torch.equal(model.batches[0], ink)
        assert torch.equal(model.batches[1], expected)

        primary, single = result["sources"]
        assert (primary, single) == ("eval.owned.stroke", "eval.own1.stroke")
        packed = _publish._TENSORS[primary]
        packed_single = _publish._TENSORS[single]
        assert packed.data_ptr() == packed_single.data_ptr()
        flat = packed.flatten()
        length = int(flat[0])
        header = json.loads(bytes(flat[1:1 + length].to(torch.uint8).tolist()))
        assert header["id"] == result["eval_id"] == options["eval_id"]
        assert result["step"] == expected_step
        stamp = -1 if expected_step is None else expected_step
        assert (header["step"], header["single"]) == (stamp, True)
        assert "parent" not in header
        offset, views = 1 + length, {}
        for role, shape in header["views"]:
            end = offset + math.prod(shape)
            views[role] = flat[offset:end].reshape(shape)
            offset = end
        assert set(views) == {"input", "output", "probs", "classification", "head.act", "occlusion"}
        assert torch.equal(views["input"], ink[0, 0])
        assert torch.equal(views["head.act"], views["output"])
        table = views["occlusion"]
        assert table.shape == (5, 12)
        assert torch.all(table[:, 0] == tag) and torch.all(table[:, 1] == stamp)
        with torch.no_grad():
            expected_scores = torch.log_softmax(model.head(expected.flatten(1)), dim=-1)
        torch.testing.assert_close(table[:, 2:], expected_scores, rtol=0, atol=1e-6)
        torch.testing.assert_close(table[0, 2:].exp(), views["probs"][0], rtol=0, atol=1e-6)
        assert table[0, 2:].argmax().item() == result["prediction"]
        assert "eval.reply" not in _publish._TENSORS

        # A failed second forward keeps the last complete frame and restores state.
        def reject_batch(_module, args, _output):
            if args[0].shape[0] > 1:
                torch.rand(1)
                raise ValueError("test occlusion failure")

        hook = model.head.register_forward_hook(reject_batch)
        try:
            replies = []
            options["eval_id"] = "b" * 32
            svc.submit(_scores_request(ink, **options), lambda *args: replies.append(args))
            assert svc.step(step) == 1
            (status, payload, error), = replies
            assert (status, payload, error["code"]) == ("error", None, "interpret.bad_request")
            assert _publish._TENSORS[primary] is packed
            assert _publish._TENSORS[single] is packed_single
            assert torch.equal(torch.random.get_rng_state(), rng)
            assert [m.training for m in model.modules()] == flags
        finally:
            hook.remove()

        # An ordinary full result in the same lane has no occlusion role.
        plain = _serve(svc, _scores_request(ink, reply="full", key="stroke", eval_id="c" * 32), step)
        flat = _publish._TENSORS[plain["sources"][0]].flatten()
        length = int(flat[0])
        header = json.loads(bytes(flat[1:1 + length].to(torch.uint8).tolist()))
        assert all(role != "occlusion" for role, _shape in header["views"])
    finally:
        handle.remove()


def test_owned_reply_cache_uses_publication_budget(eval_env, monkeypatch):
    from caliper import _programs

    model = _RecordingClassifier(4, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        svc = eval_env.eval_service
        ink = torch.zeros((1, 4))
        first = _scores_request(ink, reply="full", key="stroke", eval_id="a" * 32)
        _serve(svc, first, 20)
        retained = _publish._TENSORS["eval.owned.stroke"]
        monkeypatch.setattr(_programs, "PUBLISHED_BYTES_MAX", retained.numel() * retained.element_size())

        # The two aliases of one reply share its allocation.
        _serve(svc, _scores_request(ink, reply="full", key="stroke", eval_id="b" * 32), 20)
        replies = []
        svc.submit(_scores_request(ink, reply="full", key="morph", eval_id="c" * 32),
                   lambda *reply: replies.append(reply))
        assert svc.step(20) == 1
        (status, result, error), = replies
        assert status == "error" and result is None
        assert error["code"] == "interpret.result_limit"
        assert "eval.owned.morph" not in _publish._TENSORS
        assert "eval.own1.morph" not in _publish._TENSORS
    finally:
        handle.remove()


def test_owned_reply_storage_follows_watch_replacement(eval_env, monkeypatch):
    from caliper import _programs
    from caliper.interp import publish

    model = _RecordingClassifier(4, 3)
    handles = [caliper.watch(model, activations=False, groups=False)]
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        ink = torch.zeros((1, 4))
        old = _serve(eval_env.eval_service, _scores_request(ink, reply="full", key="stroke", eval_id="a" * 32), 20)
        full, single = old["sources"]
        retained = _publish._TENSORS[full]
        limit = retained.numel() * retained.element_size()
        monkeypatch.setattr(_programs, "PUBLISHED_BYTES_MAX", limit)

        # A newer user publication may reuse the name of an old evaluation.
        custom = torch.tensor([1.0, 2.0])
        publish(full, custom)
        publish("user.samples", custom)
        handles.append(caliper.watch(model, activations=False, groups=False))
        assert single not in _publish._TENSORS
        assert torch.equal(_publish._TENSORS[full], custom)
        assert torch.equal(_publish._TENSORS["user.samples"], custom)
        replacement = _serve(eval_env.eval_service,
                             _scores_request(ink, reply="full", key="morph", eval_id="b" * 32), 20)
        assert all(name in _publish._TENSORS for name in replacement["sources"])

        other_model = _RecordingClassifier(4, 3)
        handles.append(caliper.watch(other_model, activations=False, groups=False))
        assert all(name not in _publish._TENSORS for name in replacement["sources"])
        new = _serve(eval_env.eval_service,
                     _scores_request(ink, reply="full", key="morph", eval_id="c" * 32), 20)
        assert new["eval_id"] != replacement["eval_id"]
        assert all(name in _publish._TENSORS for name in new["sources"])
    finally:
        for handle in reversed(handles):
            handle.remove()
