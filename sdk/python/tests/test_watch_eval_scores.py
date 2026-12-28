"""The values of a scores reply: the rows of its expansion, the log probabilities, the tag and the step."""
from __future__ import annotations

import math

import numpy as np
import pytest
import torch
import torch.nn as nn
from watch_eval_cases import (
    _eval_request,
    _RecordingClassifier,
    _scores_request,
    _serve,
)
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _controls as C
from caliper import _interpret_protocol as protocol
from caliper import _publish
from caliper import _watch_eval as WE


def test_scores_reply_occlusion_rows_tag_step_and_no_other_publication(eval_env):
    torch.manual_seed(3)
    model = _RecordingClassifier(2 * 5 * 6, 4)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        with eval_env.lock:
            eval_env.state = C.RUN_RUNNING
        svc = eval_env.eval_service
        hooks = len(model.head._forward_hooks)              # the watch's own hooks
        x = torch.randn(1, 2, 5, 6)
        full = _serve(svc, _eval_request(x), 8)
        assert _serve(svc, _scores_request(x, reply="full"), 8) == full
        assert model.head_hooks[-1] == hooks + 1            # the full form hooks each picked module
        versions = {name: v for name, v in _publish._VERSIONS.items() if name != WE.REPLY_VIEW}

        # A newer request replaces the waiting one: both callers get the reply of tag 22.
        fill = -0.25
        expand = {"occlude": {"size": 2, "stride": 2, "fill": fill}}
        replies = []
        svc.submit(_scores_request(x, reply="scores", tag=21, expand=expand), lambda *a: replies.append(a))
        svc.submit(_scores_request(x, reply="scores", tag=22, expand=expand), lambda *a: replies.append(a))
        assert svc.step(9) == 1
        assert [r[0] for r in replies] == ["ok", "ok"] and replies[0][1] == replies[1][1]
        result = replies[0][1]
        assert model.head_hooks[-1] == hooks                # the scores form hooks nothing

        expected = [x.clone()]
        for oy in range(0, 5 - 2 + 1, 2):
            for ox in range(0, 6 - 2 + 1, 2):
                row = x.clone()
                row[:, :, oy:oy + 2, ox:ox + 2] = fill
                expected.append(row)
        expected = torch.cat(expected)
        assert torch.equal(model.batches[-1], expected)

        assert result == {"step": 9, "input_shape": [7, 2, 5, 6], "output_shape": [7, 4],
                          "prediction": result["prediction"], "sources": ["eval.reply"], "tag": 22}
        reply = _publish._TENSORS["eval.reply"]
        assert reply.shape == (7, 6) and reply.dtype == torch.float32
        assert torch.all(reply[:, 0] == 22) and torch.all(reply[:, 1] == 9)
        with torch.no_grad():
            np.testing.assert_allclose(reply[:, 2:].numpy(), torch.log_softmax(model.head(expected.flatten(1)), 1).numpy(),
                                       rtol=0, atol=1e-6)
        assert result["prediction"] == int(reply[0, 2:].argmax())
        assert {name: v for name, v in _publish._VERSIONS.items() if name != WE.REPLY_VIEW} == versions

        # Before the first checkpoint there is no model step: column 1 holds -1.
        with eval_env.lock:
            eval_env.state = C.RUN_NONE
        none = _serve(svc, _scores_request(x, reply="scores"), 0)
        assert none["step"] is None and none["tag"] == 0
        assert torch.all(_publish._TENSORS["eval.reply"][:, :2] == torch.tensor([0.0, -1.0]))
    finally:
        handle.remove()


def test_scores_reply_of_probability_output_takes_the_floored_log(eval_env):
    model = nn.Sequential(nn.Flatten(), nn.Linear(4, 3), nn.Softmax(dim=1))
    with torch.no_grad():
        model[1].weight.zero_()
        model[1].bias.copy_(torch.tensor([0.0, 0.0, -200.0]))
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        _serve(eval_env.eval_service, _scores_request(torch.ones(1, 4), reply="scores", tag=5), 1)
        scores = _publish._TENSORS["eval.reply"][0, 2:]
        assert scores[0].item() == pytest.approx(math.log(0.5), abs=1e-6)
        assert scores[2].item() == pytest.approx(math.log(1.17549435e-38), rel=1e-6)
    finally:
        handle.remove()


def test_scores_reply_affine_grid_order_and_signs(eval_env):
    model = _RecordingClassifier(28 * 28, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        x = torch.zeros(1, 1, 28, 28)
        x[0, 0, 13, 20] = 1.0                               # right of the center at 13.5, 13.5
        expand = {"affine": {"dx": [0, 3], "dy": [0, 2], "angles": [0, 90], "fill": 0.0}}
        result = _serve(eval_env.eval_service, _scores_request(x, reply="scores", tag=4, expand=expand), 1)
        assert result["input_shape"] == [9, 1, 28, 28]
        batch = model.batches[-1]
        assert torch.equal(batch[0], x[0])
        peaks = [divmod(int(row.argmax()), 28) for row in batch[1:]]
        # dx outer, dy middle, angles inner. +90 degrees turns the pixel counterclockwise as displayed,
        # to above the center, +dx moves it right and +dy moves it down.
        assert peaks == [(13, 20), (7, 13), (15, 20), (9, 13),
                         (13, 23), (7, 16), (15, 23), (9, 16)]
        assert all(float(row.max()) == pytest.approx(1.0, abs=1e-5) for row in batch[1:])
    finally:
        handle.remove()


def _bilinear(image: np.ndarray, rows: np.ndarray, cols: np.ndarray, fill: float) -> np.ndarray:
    """Sample ``image`` (C, H, W) at fractional pixel positions; a neighbor outside the image is ``fill``."""
    _, height, width = image.shape
    r0, c0 = np.floor(rows), np.floor(cols)
    out = np.zeros((image.shape[0],) + rows.shape)
    for dr, wr in ((0, 1 - (rows - r0)), (1, rows - r0)):
        for dc, wc in ((0, 1 - (cols - c0)), (1, cols - c0)):
            rr, cc = (r0 + dr).astype(int), (c0 + dc).astype(int)
            inside = (rr >= 0) & (rr < height) & (cc >= 0) & (cc < width)
            values = np.where(inside, image[:, np.clip(rr, 0, height - 1), np.clip(cc, 0, width - 1)], fill)
            out += wr * wc * values
    return out


def _reference_affine(image: np.ndarray, tx: float, ty: float, degrees: float, fill: float, pad: bool):
    """The two-step procedure of the reference code, computed apart from torch: pad by half the size, rotate
    about the center (tf.contrib.image.rotate), translate with the matrix [1, 0, -dx, 0, 1, -dy]
    (tf.contrib.image.transform), each step bilinear, then crop the center."""
    _, height, width = image.shape
    ph, pw = (height // 2, width // 2) if pad else (0, 0)
    canvas = np.pad(image, ((0, 0), (ph, ph), (pw, pw)), constant_values=fill)
    i, j = np.meshgrid(np.arange(canvas.shape[1], dtype=float), np.arange(canvas.shape[2], dtype=float),
                       indexing="ij")
    cy, cx = (canvas.shape[1] - 1) / 2, (canvas.shape[2] - 1) / 2
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    turned = _bilinear(canvas, s * (j - cx) + c * (i - cy) + cy, c * (j - cx) - s * (i - cy) + cx, fill)
    moved = _bilinear(turned, i - ty, j - tx, fill)
    return moved[:, ph:ph + height, pw:pw + width]


def test_scores_reply_affine_rows_match_two_bilinear_resamples(eval_env):
    # Engstrom and others' reference code pads, rotates about the center, translates and crops, each
    # resample bilinear; row 0 is the natural input.
    torch.manual_seed(11)
    height, width, fill = 9, 12, -0.3
    model = _RecordingClassifier(2 * height * width, 3)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        x = torch.rand(1, 2, height, width)
        x[0, :, 0, width - 1] = 4.0                         # a bright corner, which a rotation moves out
        grid = {"dx": [1.5, -2.0], "dy": [0.5, 3.0], "angles": [0.0, 30.0], "fill": fill}
        _serve(eval_env.eval_service, _scores_request(x, reply="scores", expand={"affine": grid}), 1)
        batch = model.batches[-1].double().numpy()
    finally:
        handle.remove()
    image = x[0].double().numpy()
    points = [(tx, ty, a) for tx in grid["dx"] for ty in grid["dy"] for a in grid["angles"]]
    expected = [image] + [_reference_affine(image, tx, ty, a, fill, True) for tx, ty, a in points]
    np.testing.assert_allclose(batch, np.stack(expected), rtol=0, atol=1e-5)
    row = 1 + points.index((-2.0, 3.0, 30.0))
    # Without the padding, the corner that the rotation moved out of the frame does not come back.
    assert np.abs(batch[row] - _reference_affine(image, -2.0, 3.0, 30.0, fill, False)).max() > 0.1
    # One composed resample differs from two at a 1.5 pixel shift.
    _, _, h, w = x.shape
    i, j = np.meshgrid(np.arange(h, dtype=float), np.arange(w, dtype=float), indexing="ij")
    c, s = math.cos(math.radians(30.0)), math.sin(math.radians(30.0))
    u, v = j - 1.5 - (w - 1) / 2, i - 0.5 - (h - 1) / 2
    composed = _bilinear(image, s * u + c * v + (h - 1) / 2, c * u - s * v + (w - 1) / 2, fill)
    assert np.abs(batch[1 + points.index((1.5, 0.5, 30.0))] - composed).max() > 1e-2


def test_scores_reply_refuses_more_rows_than_its_view_keeps(eval_env):
    model = nn.Sequential(nn.Flatten(), nn.Linear(1, 3))
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        svc = eval_env.eval_service
        grid = {"dx": list(range(64)), "dy": list(range(64)), "angles": [0], "fill": 0}   # 1 + 4,096 rows
        with pytest.raises(protocol.Refused) as refused:
            svc.submit(_scores_request(torch.ones(1, 1, 1, 1), reply="scores", expand={"affine": grid}),
                       lambda *a: None)
        assert refused.value.code == "interpret.bad_request"
        assert "eval.reply" not in _publish._TENSORS
        full = _serve(svc, _eval_request(torch.ones(4097, 1)), 2)       # the full form has no row limit
        assert full["input_shape"] == [4097, 1]
    finally:
        handle.remove()
