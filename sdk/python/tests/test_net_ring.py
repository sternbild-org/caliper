"""CUDA series copies in the network ring."""
from __future__ import annotations

import time

import pytest
import torch

pytest.importorskip("websockets")


@pytest.mark.gpu(device="cuda")
@pytest.mark.skipif(not torch.cuda.is_available(), reason="requires CUDA")
@pytest.mark.parametrize("inside_tick", [False, True])
def test_cuda_series_copy_records_completion_on_its_stream(inside_tick):
    from caliper._net_ring import NetRing

    ring = NetRing()
    ring.tap("loss", 0.0)
    series = ring.series["loss"]
    tick = ring._open_tick(time.perf_counter()) if inside_tick else None
    device = torch.device("cuda:0")
    stream = torch.cuda.Stream(device=device)
    with torch.cuda.stream(stream):
        values = torch.arange(9, device=device, dtype=torch.float32)
        ring._move(series, values, 9, device, [], tick)
    if tick is not None:
        ring._close_tick()
    chunk = series.q[-1]
    assert chunk.event is not None
    chunk.event.synchronize()
    assert chunk.ready()
    assert chunk.buf[:9].tolist() == list(range(9))
