"""Network snapshot admission, payloads, and subscriptions."""
from __future__ import annotations

import math

import numpy as np
import pytest
import torch
import torch.nn.functional as F
from net_cases import Client, run
from net_cases import mode as mode
from net_cases import server as server

import caliper
from caliper import _wire as w
from conftest import ACCELERATORS, DEVICES, requires_cuda, requires_mps


def test_no_viewer_means_no_work(server):
    assert not server.transport.attached()
    t = torch.randn(64, 64)
    assert caliper.show(t, name="idle") is False
    caliper.series(1.0, name="idle_s")                  # retained, not sent
    assert "idle" not in server.stats()["views"]         # never reached the ring


@pytest.mark.parametrize("device", DEVICES)
def test_heatmap_pooled_to_budget(server, device):
    W = torch.randn(700, 1000, device=device)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "w", pump=show)
            assert r.data_view == {"source": "data", "index": {}, "reduce": {},
                                   "budget": {"max_extent": 512, "pool": "mean"}}
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert s.kind == w.Kind.HEATMAP and a.shape == (512, 512) and a.dtype == np.float32
            ref = F.adaptive_avg_pool2d(W.cpu()[None, None], (512, 512))[0, 0].numpy()
            assert np.allclose(a, ref, atol=1e-5)
            assert s.axes == [{"dim": "row", "start": 0, "step": 1, "count": 700, "size": 512},
                              {"dim": "col", "start": 0, "step": 1, "count": 1000, "size": 512}]
            lo, hi = s.stats                     # the whole tensor's range (docs/python/caliper-lib-api.md)
            full = [pytest.approx(W.min().cpu().item()), pytest.approx(W.max().cpu().item())]
            assert [lo, hi] == full
            assert s.flags == w.SNAP_AUTO_VMIN | w.SNAP_AUTO_VMAX and s.data_view == r.data_view
            # a new budget through VIEW_REQUEST
            await c.send(w.ViewRequest(9, 1, "w", {"budget": {"max_extent": 100, "pool": "max"}}))
            rr = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 9, pump=show)
            assert rr.data_view["budget"] == {"max_extent": 100, "pool": "max"}
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.data.shape == (100, 100))
            ref = F.adaptive_max_pool2d(W.cpu()[None, None], (100, 100))[0, 0].numpy()
            assert np.array_equal(s.data.array(), ref)
            assert s.stats == full
            # a zoom keeps the colour range of the whole tensor, as the engine's slow path does
            await c.send(w.ViewRequest(10, 1, "w", {"index": {"row": [100, 200], "col": [0, 400, 4]}}))
            rr = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 10, pump=show)
            s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.data_view == rr.data_view)
            assert np.array_equal(s.data.array(), W.cpu().numpy()[100:200, 0:400:4])
            assert s.stats == full
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_mosaic_range_leaves_out_the_padding(server, device):
    x = torch.rand(10, 6, 5, device=device) + 2.0          # 10 channels: a 4x3 mosaic, 2 cells NaN
    show = lambda: caliper.show(x, name="mosaic", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "mosaic", pump=show)
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert np.isnan(a).any() and a.shape == (18, 20)
            assert s.stats == pytest.approx([float(np.nanmin(a)), float(np.nanmax(a))])
    run(go())


def finite_ends(a):
    a = a[np.isfinite(a)]
    return [float(a.min()), float(a.max())]


# MPS has no float64 tensors. CPU and CUDA also check the conversion to the wire type.
@pytest.mark.parametrize("device,dtype", [
    ("cpu", torch.float32), ("cpu", torch.float64),
    pytest.param("mps", torch.float32, marks=(pytest.mark.gpu, requires_mps)),
    pytest.param("cuda", torch.float32, marks=(pytest.mark.gpu(device="cuda"), requires_cuda)),
    pytest.param("cuda", torch.float64, marks=(pytest.mark.gpu(device="cuda"), requires_cuda)),
])
@pytest.mark.parametrize("missing", [math.nan, math.inf])
@pytest.mark.parametrize("zoom", [False, True])
def test_heatmap_range_before_zoom(server, device, dtype, missing, zoom):
    x = torch.tensor([[missing, -10], [20, 7]], dtype=dtype, device=device)
    # Only the first row contains the minimum.
    view = {"index": {"row": [1, 2]}} if zoom else {}
    show = lambda: caliper.show(x, name="heat", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "heat", view, pump=show)
            s = await c.expect(w.Snapshot, pump=show)
            expected = x[1:] if zoom else x
            np.testing.assert_equal(s.data.array(), expected.cpu().numpy())
            assert s.stats == [-10, 20]
    run(go())


# The sender takes the range of the first form on the host, and the device takes the others.
@pytest.mark.parametrize("form", ["whole", "converted", "mosaic", "pooled", "zoomed", "no finite value"])
@pytest.mark.parametrize("device", ["cpu", *ACCELERATORS])
def test_heatmap_range_covers_the_finite_values(server, device, form):
    x = torch.arange(32.0, device=device).reshape(4, 8)
    x[0, 0], x[0, 1], x[3, 7] = math.nan, math.inf, -math.inf      # the other values are 2 to 30
    view, ends = {}, [2, 30]
    if form == "converted":
        x = x.half()
    elif form == "mosaic":
        x = torch.stack([x] * 5)                                   # one cell of the 2x3 mosaic is empty
    elif form == "pooled":
        view = {"budget": {"max_extent": 2}}
    elif form == "zoomed":
        view = {"index": {"row": [1, 2]}}
    elif form == "no finite value":
        x, ends = torch.full_like(x, math.inf), [math.nan, math.nan]
    show = lambda: caliper.show(x, name="heat", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "heat", view, pump=show)
            s = await c.expect(w.Snapshot, pump=show)
            assert s.stats == pytest.approx(ends, nan_ok=True)
    run(go())


@pytest.mark.parametrize("device", ["cpu", *ACCELERATORS])
def test_a_zoom_keeps_the_range_of_the_index_and_the_reduction(server, device):
    x = torch.tensor([[[0.0, 1.0], [2.0, 3.0]], [[10.0, 20.0], [30.0, 40.0]]], device=device)
    show = lambda: caliper.show(x, name="heads", rate=0, dims=("head", "query", "key"))  # noqa: E731
    cases = [
        ({"index": {"head": 1}}, [[10, 20], [30, 40]], [10, 40]),
        ({"index": {"head": 1, "query": [0, 1]}}, [[10, 20]], [10, 40]),
        ({"index": {}, "reduce": {"head": "mean"}}, [[5, 10.5], [16, 21.5]], [5, 21.5]),
        ({"index": {"query": [0, 1]}, "reduce": {"head": "mean"}}, [[5, 10.5]], [5, 21.5]),
        # a range on the dim that the reduction removes selects data, and it is no zoom
        ({"index": {"head": [1, 2]}, "reduce": {"head": "mean"}}, [[10, 20], [30, 40]], [10, 40]),
        ({"index": {"query": [0, 1]}, "tile": "head"}, [[0, 1, 10, 20]], [0, 40]),
        ({"index": {"head": 1, "query": [0, 1]}, "budget": {"max_extent": 1}}, [[15]], [10, 40]),
    ]

    async def go():
        async with Client(server) as c:
            for sub, (view, shown, ends) in enumerate(cases, 1):
                await c.subscribe(sub, "heads", view, pump=show)
                s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == sub)
                assert s.data.array().tolist() == shown, view
                assert s.stats == ends, view
    run(go())


@pytest.mark.parametrize("dims", [2, 3])
@pytest.mark.parametrize("device", ["cpu", *ACCELERATORS])
def test_the_ranges_of_points_cover_the_finite_values(server, device, dims):
    z = torch.arange(10.0 * dims, device=device).reshape(10, dims)
    values = torch.arange(10.0, device=device)
    z[0, 0], z[1, 1], values[0], values[2] = math.nan, math.inf, math.nan, -math.inf
    show = lambda: caliper.points(z, values, name="cloud", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            for sub, (view, rows) in enumerate([({}, slice(None)), ({"budget": {"max_points": 5}}, slice(0, 10, 2))], 1):
                await c.subscribe(sub, "cloud", view, pump=show)
                s = await c.expect(w.Snapshot, pump=show, pred=lambda m: m.sub == sub)
                sent = z.cpu().numpy()[rows]
                box = [end for k in range(dims) for end in finite_ends(sent[:, k])]
                assert s.stats == finite_ends(values.cpu().numpy()[rows]) + box + [0, 0] * (3 - dims)
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_image(server, device):
    img = torch.rand(3, 600, 300, device=device)
    show = lambda: caliper.show(img, name="img", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "img", pump=show)
            assert r.data_view["budget"] == {"max_extent": 512}
            s = await c.expect(w.Snapshot, pump=show)
            a = s.data.array()
            assert s.kind == w.Kind.IMAGE and a.shape == (512, 300, 4) and a.dtype == np.uint8
            assert (a[..., 3] == 255).all()
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_points_sampled_with_their_labels(server, device):
    n = 250_000
    z = torch.randn(n, 3, device=device)
    labels = (torch.arange(n, device=device) % 7).float()
    pts = lambda: caliper.points(z, labels, name="emb", classes=7, rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            r = await c.subscribe(1, "emb", pump=pts)
            assert r.data_view["budget"] == {"max_points": 100_000}
            s = await c.expect(w.Snapshot, pump=pts)
            d, aux = s.data.array(), s.aux.array()
            assert d.shape == (100_000, 3) and aux.shape == (100_000,)
            rows = np.arange(100_000, dtype=np.int64) * n // 100_000
            assert np.array_equal(d, z.cpu().numpy()[rows])
            assert np.array_equal(aux, (rows % 7).astype(np.float32))      # same rows
            assert s.points_dims == 3 and s.label_count == 7
            assert s.stats[2] == pytest.approx(d[:, 0].min()) and s.stats[7] == pytest.approx(d[:, 2].max())
            # the stride sample is stable while N does not change
            s2 = await c.expect(w.Snapshot, pump=pts, pred=lambda m: m.seq > s.seq)
            assert np.array_equal(s2.data.array(), d)
            await c.send(w.ViewRequest(5, 1, "emb", {"budget": {"max_points": 1000}}))
            await c.expect(w.ViewReply, pred=lambda m: m.request_id == 5, pump=pts)
            s3 = await c.expect(w.Snapshot, pump=pts, pred=lambda m: m.data.shape[0] == 1000)
            assert s3.axes == [{"dim": "point", "start": 0, "step": 1, "count": n, "size": 1000}]
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_points_2d_compact(server, device):
    z = torch.randn(500, 2, device=device)
    pts = lambda: caliper.points(z, name="p2", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "p2", pump=pts)
            s = await c.expect(w.Snapshot, pump=pts)
            assert s.data.array().shape == (500, 2) and s.aux is None and s.points_dims == 2
            assert np.array_equal(s.data.array(), z.cpu().numpy())
    run(go())


@pytest.mark.parametrize("device", DEVICES)
def test_histogram(server, device):
    x = torch.randn(10_000, device=device)
    hist = lambda: caliper.histogram(x, name="h", bins=32, rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "h", pump=hist)
            s = await c.expect(w.Snapshot, pump=hist)
            a = s.data.array()
            assert s.kind == w.Kind.HISTOGRAM and a.shape == (32,) and a.sum() == 10_000
            assert s.stats[0] == pytest.approx(x.min().cpu().item())
            assert s.axes == []
    run(go())


def test_bad_requests(server):
    W = torch.randn(32, 32)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.expect(w.Views)
            await c.send(w.Subscribe(1, "nope", 1))
            r = await c.expect(w.ViewReply)
            assert r.error["code"] == w.ERR_UNKNOWN_VIEW
            await c.subscribe(2, "w", pump=show)
            for req in ({"index": {"row": [4, 0]}}, {"reduce": {"row": "mean"}},
                        {"source": "other"}, {"budget": {"max_extent": 0}}, {"tile": "row"}):
                await c.send(w.ViewRequest(7, 2, "w", req))
                r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 7)
                assert r.error["code"] == w.ERR_BAD_DATA_VIEW, req
            await c.send(w.ViewRequest(8, 99, "w", {}))
            r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 8)
            assert r.error["code"] == w.ERR_UNKNOWN_SUBSCRIPTION
            await c.send(w.Subscribe(3, "w", 3, None, {"index": {"row": 1}}))
            r = await c.expect(w.ViewReply, pred=lambda m: m.request_id == 3)
            assert r.error["code"] == w.ERR_BAD_DATA_VIEW
            # the subscription that failed does not exist; the good one still delivers
            s = await c.expect(w.Snapshot, pump=show)
            assert s.sub == 2
    run(go())


def test_remove_ends_subscriptions(server):
    W = torch.randn(16, 16)
    show = lambda: caliper.show(W, name="gone", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as c:
            await c.subscribe(1, "gone", pump=show)
            await c.expect(w.Snapshot, pump=show)
            caliper.remove("gone")
            # Only a list after the snapshot can confirm removal. The inbox can
            # still hold the empty list from the initial attachment.
            while True:
                v = await c.recv()
                if isinstance(v, w.Views) and all(x["name"] != "gone" for x in v.views):
                    break
            assert v.session == server.session
            assert server.stats()["connections"][0]["subscriptions"] == 0
    run(go())


def test_two_viewers_share_a_group(server):
    W = torch.randn(64, 64)
    show = lambda: caliper.show(W, name="w", rate=0)  # noqa: E731

    async def go():
        async with Client(server) as a, Client(server) as b:
            await a.subscribe(1, "w", pump=show)
            await b.subscribe(5, "w", pump=show)
            sa = await a.expect(w.Snapshot, pump=show)
            sb = await b.expect(w.Snapshot, pump=show)
            assert (sa.sub, sb.sub) == (1, 5)
            assert server.stats()["views"]["w"]["groups"] == 1
    run(go())
