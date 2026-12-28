"""The requests, the model and the environment that the tests of run.eval share."""
from __future__ import annotations

import base64

import numpy as np
import pytest
import torch
import torch.nn as nn

import caliper
from caliper import _controls as C
from caliper import _env_gen, _publish, _scene
from caliper import _interpret_protocol as protocol
from caliper import _watch_run as R
from caliper import _wire as w

EVAL_CAPS = [w.CAP_CONTROLS, w.CAP_SELECTION, w.CAP_INTERPRETATION]
RAW_CHUNK_BYTES = 3072  # 3072 raw bytes -> 4096 base64 characters


def _encode_eval_params(tensor: torch.Tensor, *, chunk_bytes: int = RAW_CHUNK_BYTES) -> dict:
    arr = np.ascontiguousarray(tensor.detach().cpu().numpy(), dtype="<f4")
    raw = arr.tobytes()
    chunks = [
        base64.b64encode(raw[i:i + chunk_bytes]).decode("ascii")
        for i in range(0, len(raw), chunk_bytes)
    ]
    return {"shape": [int(d) for d in tensor.shape], "data_b64": chunks}


def _eval_request(tensor: torch.Tensor, *, chunk_bytes: int = RAW_CHUNK_BYTES) -> dict:
    return {
        "version": 1,
        "method": protocol.EVAL_METHOD,
        "params": _encode_eval_params(tensor, chunk_bytes=chunk_bytes),
    }


def _scores_request(x, **options):
    req = _eval_request(x)
    req["params"].update(options)
    return req


def _keyed(x, key, tag, **options):
    return _scores_request(x, reply="scores", tag=tag, key=key, **options)


def _serve(svc, request, step):
    replies = []
    svc.submit(request, lambda *args: replies.append(args))
    assert svc.step(step) == 1
    assert len(replies) == 1 and replies[0][0] == "ok", replies
    return replies[0][1]


class _RecordingClassifier(nn.Module):
    """Records each batch it sees and how many forward hooks its head carries during the pass."""

    def __init__(self, inputs: int, classes: int):
        super().__init__()
        self.head = nn.Linear(inputs, classes)
        self.batches = []
        self.head_hooks = []

    def forward(self, x):
        self.batches.append(x.detach().clone())
        self.head_hooks.append(len(self.head._forward_hooks))
        return self.head(x.flatten(1))


@pytest.fixture
def eval_env(monkeypatch):
    """Fresh Controls and server environment (pure-Python sender for wire round-trips)."""
    caliper.close()
    monkeypatch.setenv(_env_gen.CALIPER_SESSION, "0")
    monkeypatch.setenv(_env_gen.CALIPER_NETIO, "0")
    c = C.Controls()
    monkeypatch.setattr(C, "CONTROLS", c)
    monkeypatch.setattr(caliper, "_CTL", c)
    monkeypatch.setattr(C, "WAIT_POLL_S", 0.05)
    monkeypatch.setattr(caliper, "_auto_tried", False)
    _publish._clear()
    yield c
    with c.lock:
        c.state = C.RUN_RUNNING
        c.cond.notify_all()
    if c.eval_service is not None:
        c.eval_service.detach()
    server = caliper._server
    if server is not None:
        server.close()
    caliper.close()
    _publish._clear()
    _scene.forget(R.SCENE_NAME)
