"""Network frame size limits for snapshot delivery."""
from __future__ import annotations

import asyncio

import numpy as np
import pytest
import torch
from net_cases import Client, run
from net_cases import mode as mode
from net_cases import server as server

import caliper
from caliper import _wire as w


def test_largest_views_fit_one_frame():
    """What resolution accepts encodes in one frame with a long head: a heatmap
    at the largest payload accepted, points at LIMIT_MAX_POINTS with labels
    and a histogram at MAX_BINS; one cell more than the heatmap does not."""
    from caliper import _dataview as dv
    names = {"index": {"layer" * 12 + str(i): [0, 4096, 1] for i in range(6)}}  # metadata of some size
    rows = w.MAX_PAYLOAD_BYTES // 4 // 4096
    cases = [(w.Kind.HEATMAP, np.zeros((rows, 4096), np.float32), None),
             (w.Kind.POINTS, np.zeros((w.LIMIT_MAX_POINTS, 3), np.float32),
              np.zeros(w.LIMIT_MAX_POINTS, np.float32)),
             (w.Kind.HISTOGRAM, np.zeros(w.MAX_BINS, np.float32), None)]
    for kind, data, aux in cases:
        _, n = w.encode_parts(w.Snapshot(1, "v" * 63, 2**40, 2**60, kind, names, data, aux=aux,
                                         stats=[1e30] * w.MAX_STATS))
        assert n <= w.MAX_FRAME_BYTES, (kind, n)
    view = {"id": 1, "name": "w", "kind": 1, "default": {},
            "sources": [{"name": "data", "dtype": "f32",
                         "dims": [{"name": "row", "size": 4096}, {"name": "col", "size": 4096}]}]}
    with pytest.raises(dv.DataViewError, match="ask for a smaller max_extent, at most 4063 here"):
        dv.resolve(view, {"budget": {"max_extent": 4096}})
    assert dv.resolve(view, {"budget": {"max_extent": 4031}})["budget"]["max_extent"] == 4031


def test_a_view_too_large_for_a_frame_is_refused(server):
    """max_extent 4096 on a 4096 by 4096 weight is refused with bad_data_view,
    and the connection goes on: the same subscription with a smaller budget
    gets its snapshots."""
    W = torch.zeros(4096, 4096)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "w", {"budget": {"max_extent": 4096}}, pump=show)
            assert r.error is not None and r.error["code"] == w.ERR_BAD_DATA_VIEW, r.error
            assert "ask for a smaller max_extent, at most 4063 here" in r.error["message"]
            r = await c.subscribe(1, "w", {"budget": {"max_extent": 1024}}, pump=show)
            assert r.error is None
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1)
            return s.data.shape
    assert run(go()) == (1024, 1024)


def test_a_snapshot_over_the_frame_limit_is_not_sent(server, mode, monkeypatch):
    """A snapshot that cannot be encoded (only possible past resolution, so it
    is handed to the native sender directly here) is counted and dropped, not
    sent as an empty message, and the connection goes on."""
    if mode != "native":
        pytest.skip("the native sender's publish() is the path past resolution")
    W = torch.randn(32, 32)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731
    big = np.zeros(w.MAX_FRAME_BYTES // 4 + 1, np.float32)

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "w", pump=show)
            await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1)
            caliper.show(W, name="oversize", rate=0)
            joined = asyncio.Event()
            loop = asyncio.get_running_loop()
            join = server.producer.join

            def record_join(link, sub):
                join(link, sub)
                if sub.view == "oversize":
                    loop.call_soon_threadsafe(joined.set)

            with monkeypatch.context() as hooks:
                hooks.setattr(server.producer, "join", record_join)
                reply = await c.subscribe(2, "oversize")
                assert reply.error is None
                await joined.wait()
            v = server.ring.views["oversize"]
            gid = next(iter(v.groups.values())).__dict__["gid"]
            failed = server.stats()["producer"]["encode_failed"]
            server.nio.publish(gid, "oversize", 10_000, 0, int(w.Kind.HEATMAP), "[]", "", 0, 0,
                               0.0, 1.0, 0, 0,
                               0, -1, int(w.DType.F32), [big.size, 1], big.ctypes.data, big.nbytes, 0, 0,
                               "", False, 0, 0)
            # The native sender serves the least recently sent subscription first.
            # Sub 2 has never sent a frame, so it precedes a new snapshot from sub 1.
            seq = server.ring.views["w"].seq
            await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == 1 and m.seq > seq)
            assert server.stats()["producer"]["encode_failed"] == failed + 1
            assert not any(isinstance(m, w.Snapshot) and m.sub == 2 for m in c.inbox)
    run(go())
