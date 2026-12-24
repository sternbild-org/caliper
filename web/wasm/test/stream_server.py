"""A synthetic producer for testing Caliper's browser views (web/wasm).

It serves one session over wire protocol v3 on 127.0.0.1, with the shared
codec in sdk/python/caliper/_wire.py and the websockets package, the way
caliper.serve() does: the WebSocket endpoint /v3/stream?token=<token>, and the
files of a build directory (then of test/pages) over plain HTTP on the same
port, so a test page and its module come from the producer's own origin, as
with caliper.serve(). Static files carry Access-Control-Allow-Origin: *, which
a page of another origin needs to load the module (README.md, "Serving").

Views:
  activations  heatmap (H, W) f32, a moving 2-D pattern; its source has a
               "layer" dim of 4, and the data view's index picks the layer
  loss         series, a noisy decaying curve, several values per tick
  histogram    histogram of 64 bins over [-4, 4], a drifting normal sample
  image        image (H, W, 4) u8, a moving colour pattern
  edges        heatmap (64, 64) f32 of colormap edge cases on a fixed decreasing
               range (vmin 1, vmax -1): values on each side of every index
               boundary, NaN and the infinities, alternating with an increasing
               range [-3, 5] every other snapshot
  embedding    points (N, D) f32 in 8 clusters with categorical labels, turning
               slowly (--points N, --dims 2 or 3)

Usage:
  python stream_server.py --site <build dir> [--port 0]
                          [--heat 256x192]
It prints one line "READY <port> <token>" when it listens, and "EVENT ..."
for every viewer event. It never binds anything but 127.0.0.1.
"""
from __future__ import annotations

import argparse
import asyncio
import hmac
import math
import mimetypes
import os
import secrets
import sys
import time
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

import numpy as np
from websockets.asyncio.server import serve
from websockets.datastructures import Headers
from websockets.exceptions import ConnectionClosed
from websockets.http11 import Response

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "sdk" / "python"))
from caliper import _wire as w  # noqa: E402

STEPS_PER_TICK = 4
RETAIN = 16384


class Session:
    """The producer's state: the views and the series history."""

    def __init__(self, heat_w: int, heat_h: int, points: int = 4000, dims: int = 3):
        self.id = "synthetic"
        self.start_ms = int(time.time() * 1000)
        self.w, self.h = heat_w, heat_h
        self.t0 = time.monotonic()
        self.seq = {"activations": 0, "histogram": 0, "image": 0, "embedding": 0, "edges": 0}
        self.n, self.dims = points, dims
        rng = np.random.default_rng(7)
        self.labels = (np.arange(points) % 8).astype(np.float32)
        ang = 2 * np.pi * self.labels / 8
        centres = np.stack([np.cos(ang), np.sin(ang), 0.5 * np.cos(2 * ang)], axis=1) * 3.0
        self.cloud = (centres + rng.standard_normal((points, 3)) * 0.6).astype(np.float32)
        self.series = np.zeros(0, dtype=np.float32)
        self.total = 0
        self.rng = np.random.default_rng(12345)
        self.views = [
            {"id": 1, "name": "activations", "kind": int(w.Kind.HEATMAP),
             "sources": [{"name": "activations", "dtype": "f32",
                          "dims": [{"name": "layer", "size": 4}, {"name": "row", "size": heat_h},
                                   {"name": "col", "size": heat_w}]}],
             "default": {"index": {"layer": 0}}},
            {"id": 2, "name": "loss", "kind": int(w.Kind.SERIES), "sources": []},
            {"id": 3, "name": "histogram", "kind": int(w.Kind.HISTOGRAM),
             "sources": [{"name": "values", "dtype": "f32", "dims": [{"name": "sample", "size": 4096}]}]},
            {"id": 6, "name": "edges", "kind": int(w.Kind.HEATMAP),
             "sources": [{"name": "edges", "dtype": "f32", "dims": [{"name": "row", "size": 64},
                                                                  {"name": "col", "size": 64}]}]},
            {"id": 5, "name": "embedding", "kind": int(w.Kind.POINTS),
             "sources": [{"name": "hidden", "dtype": "f32", "dims": [{"name": "sample", "size": points}]}]},
            {"id": 4, "name": "image", "kind": int(w.Kind.IMAGE),
             "sources": [{"name": "image", "dtype": "u8",
                          "dims": [{"name": "row", "size": heat_h}, {"name": "col", "size": heat_w}]}]},
        ]

    def identity(self) -> dict:
        return {"id": self.id, "script": "stream_server.py", "pid": os.getpid(),
                "start_unix_ms": self.start_ms}

    def view(self, name: str) -> dict | None:
        return next((v for v in self.views if v["name"] == name), None)

    def heatmap(self, layer: int) -> np.ndarray:
        t = time.monotonic() - self.t0
        y, x = np.mgrid[0:self.h, 0:self.w].astype(np.float32)
        cx = self.w * (0.5 + 0.3 * math.cos(t * 0.9))
        cy = self.h * (0.5 + 0.3 * math.sin(t * 0.9))
        f = 1.0 + 0.5 * layer
        v = (0.6 * np.sin(0.07 * f * x + 1.4 * t) * np.cos(0.09 * f * y - 0.8 * t)
             + 0.3 * np.sin(0.025 * (x + 2 * y) + 0.5 * t)
             + 1.4 * np.exp(-(((x - cx) / 22.0) ** 2 + ((y - cy) / 22.0) ** 2)))
        return v.astype(np.float32)

    def image(self) -> np.ndarray:
        t = time.monotonic() - self.t0
        y, x = np.mgrid[0:self.h, 0:self.w].astype(np.float32)
        rgba = np.empty((self.h, self.w, 4), dtype=np.uint8)
        rgba[..., 0] = (127.5 + 127.5 * np.sin(0.05 * x + t)).astype(np.uint8)
        rgba[..., 1] = (127.5 + 127.5 * np.sin(0.04 * y - 0.7 * t)).astype(np.uint8)
        rgba[..., 2] = (127.5 + 127.5 * np.cos(0.03 * (x - y) + 0.4 * t)).astype(np.uint8)
        rgba[..., 3] = 255
        return rgba

    def points(self) -> tuple[np.ndarray, list]:
        t = time.monotonic() - self.t0
        c, s_ = math.cos(0.2 * t), math.sin(0.2 * t)
        p = self.cloud @ np.array([[c, -s_, 0.0], [s_, c, 0.0], [0.0, 0.0, 1.0]], dtype=np.float32)
        p = p[:, :self.dims].copy()
        lo, hi = p.min(axis=0), p.max(axis=0)
        z = (float(lo[2]), float(hi[2])) if self.dims == 3 else (0.0, 0.0)
        stats = [0.0, 7.0, float(lo[0]), float(hi[0]), float(lo[1]), float(hi[1]), *z]
        return p, stats

    def edges(self, vmin: float, vmax: float) -> np.ndarray:
        """Values on both sides of every index boundary of [vmin, vmax], and NaN and +-inf."""
        lo, hi = np.float32(vmin), np.float32(vmax)
        k = np.arange(256, dtype=np.float32)
        b = lo + (k - np.float32(0.5)) / np.float32(255) * (hi - lo)
        vals = np.concatenate([b, np.nextafter(b, np.float32(np.inf)), np.nextafter(b, np.float32(-np.inf)),
                               np.nextafter(np.nextafter(b, np.float32(np.inf)), np.float32(np.inf)),
                               np.array([np.nan, np.inf, -np.inf, 0.0, -0.0, lo, hi, 1e30, -1e30],
                                        dtype=np.float32)])
        out = np.resize(vals, 64 * 64).astype(np.float32)
        self.rng.shuffle(out)
        return out.reshape(64, 64)

    def histogram(self) -> np.ndarray:
        t = time.monotonic() - self.t0
        sample = self.rng.normal(math.sin(t * 0.5), 1.0 + 0.3 * math.cos(t * 0.3), 4096)
        counts, _ = np.histogram(sample, bins=64, range=(-4.0, 4.0))
        return counts.astype(np.float32)

    def append_series(self) -> None:
        s = self.total + np.arange(STEPS_PER_TICK, dtype=np.float64)
        v = (2.2 * np.exp(-s / 450.0) + 0.12
             + 0.06 * np.exp(-s / 1500.0) * self.rng.standard_normal(STEPS_PER_TICK)
             + 0.01 * self.rng.standard_normal(STEPS_PER_TICK)).astype(np.float32)
        self.series = np.concatenate([self.series, v])[-RETAIN:]
        self.total += STEPS_PER_TICK


async def serve_viewer(ws, session: Session):
    subscriptions = {}
    try:
        hello = w.decode(await ws.recv())
    except ConnectionClosed:
        return
    if not isinstance(hello, w.Hello) or hello.role != "viewer":
        await ws.close(w.CLOSE_ROLE_REFUSED)
        return
    await ws.send(w.encode(w.Welcome("producer", ["events"], {"name": "stream_server", "version": "1"},
                                     session.identity())))
    await ws.send(w.encode(w.Sessions([{**session.identity(), "state": "live",
                                        "views": len(session.views)}])))
    await ws.send(w.encode(w.Views(list(session.views), session.id)))

    async def publish(sub_id, name, dv):
        stamp = time.monotonic_ns()
        if name == "loss":
            await ws.send(w.encode(w.Series(sub_id, name, 0, session.total, stamp, session.series)))
            return
        session.seq[name] += 1
        if name == "activations":
            layer = dv.get("index", {}).get("layer", 0)
            data = session.heatmap(layer if isinstance(layer, int) else 0)
            snap = w.Snapshot(sub_id, name, session.seq[name], stamp, int(w.Kind.HEATMAP),
                              dv, data, colormap=0, flags=3,
                              stats=[float(data.min()), float(data.max())])
        elif name == "histogram":
            snap = w.Snapshot(sub_id, name, session.seq[name], stamp, int(w.Kind.HISTOGRAM),
                              dv, session.histogram(), stats=[-4.0, 4.0])
        elif name == "edges":
            vmin, vmax = (1.0, -1.0) if session.seq[name] % 2 else (-3.0, 5.0)
            snap = w.Snapshot(sub_id, name, session.seq[name], stamp, int(w.Kind.HEATMAP),
                              dv, session.edges(vmin, vmax), colormap=1,
                              flags=0, vmin=vmin, vmax=vmax)
        elif name == "embedding":
            data, stats = session.points()
            snap = w.Snapshot(sub_id, name, session.seq[name], stamp, int(w.Kind.POINTS),
                              dv, data, aux=session.labels, stats=stats,
                              points_dims=session.dims, label_count=8)
        elif name == "image":
            snap = w.Snapshot(sub_id, name, session.seq[name], stamp, int(w.Kind.IMAGE),
                              dv, session.image())
        else:
            return
        await ws.send(w.encode(snap))

    async for raw in ws:
        msg = w.decode(raw)
        if isinstance(msg, (w.Subscribe, w.ViewRequest)):
            view = session.view(msg.view)
            try:
                if isinstance(msg, w.ViewRequest) and subscriptions.get(msg.sub) != msg.view:
                    raise w.MessageError("unknown_subscription", f"no subscription {msg.sub}")
                if view is None:
                    raise w.MessageError("unknown_view", f"no view {msg.view!r}")
                dv = w.resolve_data_view(view, msg.data_view, retain=RETAIN)
            except w.MessageError as e:
                await ws.send(w.encode(w.ViewReply(msg.request_id, msg.sub, msg.view, error={
                    "code": e.code, "message": str(e)})))
                continue
            subscriptions[msg.sub] = msg.view
            await ws.send(w.encode(w.ViewReply(msg.request_id, msg.sub, msg.view, dv)))
            await publish(msg.sub, msg.view, dv)
        elif isinstance(msg, w.Unsubscribe):
            subscriptions.pop(msg.sub, None)
        elif isinstance(msg, w.Ping):
            await ws.send(w.encode(w.Pong(msg.nonce)))
        elif isinstance(msg, w.Event):
            print("EVENT", msg.view, msg.type, msg.detail, flush=True)
        elif isinstance(msg, w.Bye):
            return


def make_request_handler(site: Path | None, token: str, pages: Path | None = None):
    def process_request(connection, request):
        parts = urlsplit(request.path)
        if parts.path == "/v3/stream":
            got = parse_qs(parts.query).get("token", [""])[0]
            if not hmac.compare_digest(got.encode(), token.encode()):
                return connection.respond(403, "Forbidden\n")
            return None   # go on with the upgrade
        name = parts.path.lstrip("/") or "demo.html"
        path = None
        for root in (site, pages):   # the build directory first, then the test pages
            if root is None:
                continue
            p = (root / name).resolve()
            if p.is_file() and root.resolve() in p.parents:
                path = p
                break
        if path is None:
            return connection.respond(404, "Not Found\n")
        ctype = {".wasm": "application/wasm", ".js": "text/javascript", ".html": "text/html",
                 ".ttf": "font/ttf"}.get(path.suffix) or mimetypes.guess_type(name)[0] or "application/octet-stream"
        body = path.read_bytes()
        headers = Headers([("Content-Type", ctype), ("Content-Length", str(len(body))),
                           ("Cache-Control", "no-store"), ("Access-Control-Allow-Origin", "*")])
        return Response(200, "OK", headers, body)
    return process_request


async def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--site", type=Path, default=None)
    ap.add_argument("--pages", type=Path, default=HERE / "pages")
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--heat", default="256x192")
    ap.add_argument("--token", default=None)
    ap.add_argument("--points", type=int, default=4000)
    ap.add_argument("--dims", type=int, default=3, choices=(2, 3))
    args = ap.parse_args()
    heat_w, heat_h = (int(x) for x in args.heat.split("x"))
    token = args.token or secrets.token_urlsafe(16)
    session = Session(heat_w, heat_h, args.points, args.dims)

    session.append_series()

    async def handler(ws):
        await serve_viewer(ws, session)

    async with serve(handler, "127.0.0.1", args.port, process_request=make_request_handler(args.site, token, args.pages),
                     compression=None, max_size=w.MAX_FRAME_BYTES, ping_interval=None) as server:
        port = server.sockets[0].getsockname()[1]
        print("READY", port, token, flush=True)
        await server.serve_forever()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
