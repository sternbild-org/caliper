"""The request checks of caliper._interpret_protocol for run.eval, and their use in the wire codec."""
from __future__ import annotations

import base64
import json
import pathlib
import struct

import pytest
import torch
from watch_eval_cases import _encode_eval_params, _eval_request

from caliper import _interpret_protocol as protocol
from caliper import _wire as w


def test_protocol_valid_eval_payloads():
    assert protocol.EVAL_METHOD == "run.eval"
    assert protocol.EVAL_METHOD in protocol.READ_METHODS
    assert protocol.EVAL_METHOD in protocol.METHODS
    assert protocol.EVAL_INPUT_ELEMENTS_MAX == 4194304
    assert protocol.EVAL_B64_ELEMENTS_MAX == 16384
    assert protocol.EVAL_INPUT_RANK_MAX == 8
    assert protocol.EVAL_B64_CHUNKS_MAX == 22

    # 28x28 = 784 floats -> 3136 bytes -> 2 base64 chunks
    mnist_x = torch.linspace(-1.0, 1.0, 784).reshape(1, 1, 28, 28)
    req_mnist = _eval_request(mnist_x)
    assert len(req_mnist["params"]["data_b64"]) == 2
    assert protocol.request(req_mnist)
    msg = w.Control(1, "interpret", interpretation=req_mnist)
    decoded = w.decode(w.encode(msg))
    assert decoded == msg

    # Max payload: 16,384 floats -> 65,536 bytes -> 22 chunks (21*3072 + 1024)
    max_x = torch.arange(16384, dtype=torch.float32).reshape(128, 128)
    req_max = _eval_request(max_x)
    assert len(req_max["params"]["data_b64"]) == 22
    assert all(len(c) <= protocol.MAX_STRING for c in req_max["params"]["data_b64"])
    assert protocol.request(req_max)
    decoded_max = w.decode(w.encode(w.Control(2, "interpret", interpretation=req_max)))
    assert decoded_max.interpretation == req_max

    # Rank 8 boundary
    rank8 = torch.zeros((1, 1, 1, 1, 2, 2, 2, 2), dtype=torch.float32)
    assert protocol.request(_eval_request(rank8))


def test_protocol_rejects_invalid_eval_payloads():
    one_float = base64.b64encode(struct.pack("<f", 1.5)).decode("ascii")
    nan_float = base64.b64encode(struct.pack("<f", float("nan"))).decode("ascii")
    inf_float = base64.b64encode(struct.pack("<f", float("inf"))).decode("ascii")
    ninf_float = base64.b64encode(struct.pack("<f", float("-inf"))).decode("ascii")
    over_max = torch.zeros(16385, dtype=torch.float32)

    bad_params = [
        {},
        {"shape": [1]},
        {"data_b64": [one_float]},
        {"shape": [1], "data_b64": [one_float], "extra": 1},
        {"shape": [], "data_b64": [one_float]},
        {"shape": [0], "data_b64": [one_float]},
        {"shape": [-1], "data_b64": [one_float]},
        {"shape": [True], "data_b64": [one_float]},
        {"shape": [1.0], "data_b64": [one_float]},
        {"shape": [1] * 9, "data_b64": [one_float]},
        {"shape": [16385], "data_b64": [one_float]},
        _encode_eval_params(over_max),
        {"shape": [129, 128], "data_b64": [one_float]},
        {"shape": [1], "data_b64": []},
        {"shape": [23], "data_b64": [one_float] * 23},
        {"shape": [1], "data_b64": [""]},
        {"shape": [1], "data_b64": ["A" * 4097]},
        {"shape": [1], "data_b64": ["===="]},
        {"shape": [1], "data_b64": ["not!valid!b64"]},
        {"shape": [1], "data_b64": [one_float + "\n"]},
        {"shape": [1], "data_b64": ["é==="]},
        {"shape": [2], "data_b64": [one_float]},
        {"shape": [1], "data_b64": [one_float, one_float]},
        {"shape": [1], "data_b64": [base64.b64encode(b"\x00\x00\x00").decode("ascii")]},
        {"shape": [1], "data_b64": [nan_float]},
        {"shape": [1], "data_b64": [inf_float]},
        {"shape": [1], "data_b64": [ninf_float]},
    ]
    for params in bad_params:
        req = {"version": 1, "method": protocol.EVAL_METHOD, "params": params}
        assert not protocol.request(req), f"unexpectedly accepted {params!r}"
        with pytest.raises(w.MessageError):
            w.encode(w.Control(1, "interpret", interpretation=req))

EVAL_REPLY_CASES = json.loads(
    (pathlib.Path(__file__).resolve().parents[3] / "tests/support/fixtures/wire_v3/eval_reply.json").read_text())


@pytest.mark.parametrize("case", EVAL_REPLY_CASES, ids=lambda c: c["name"])
def test_protocol_scores_reply_keys_match_shared_cases(case):
    req = case["request"]
    assert protocol.request(req) is case["accepted"]
    if case["accepted"]:
        assert w.decode(w.encode(w.Control(1, "interpret", interpretation=req))).interpretation == req
    else:
        with pytest.raises(w.MessageError):
            w.encode(w.Control(1, "interpret", interpretation=req))
