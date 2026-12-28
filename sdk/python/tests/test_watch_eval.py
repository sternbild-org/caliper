"""The full result of run.eval on a watched PyTorch model, and its path to a viewer."""
from __future__ import annotations

import json
import math
import os
import pathlib
import statistics
import subprocess
import sys
import threading
import time

import numpy as np
import pytest
import torch
import torch.nn as nn
import torch.nn.functional as F
from process_end import end_processes
from test_dataview import FakeTransport
from test_net_controls import NATIVE, Viewer, run, until
from watch_eval_cases import EVAL_CAPS, _eval_request, _scores_request
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _controls as C
from caliper import _interpret_protocol as protocol
from caliper import _publish, _scene
from caliper import _watch_eval as WE
from caliper import _watch_run as R
from caliper import _wire as w
from caliper._env_gen import CALIPER_DATA_DIR, CALIPER_MNIST_DATA_DIR, CALIPER_NETIO, CALIPER_SESSION
from caliper.examples.mnist import MNIST_MEAN, MNIST_STD
from caliper.examples.mnist import Net as MnistNet


def _untile(snapshot: w.Snapshot) -> np.ndarray:
    assert snapshot.tile is not None
    assert len(snapshot.axes) == 3
    channels = snapshot.axes[0]["size"]
    height = snapshot.axes[1]["size"]
    width = snapshot.axes[2]["size"]
    cols = snapshot.tile["cols"]
    grid = snapshot.data.array()
    out = np.empty((channels, height, width), dtype=np.float32)
    for idx in range(channels):
        r, c = divmod(idx, cols)
        out[idx] = grid[r * height:(r + 1) * height, c * width:(c + 1) * width]
    return out


def test_special_model_outputs_dtypes_and_module_cap(eval_env):
    # 1. Binary logit output + float64 weights + dict output
    class BinaryDictModel(nn.Module):
        def __init__(self):
            super().__init__()
            self.fc = nn.Linear(3, 1).double()
            with torch.no_grad():
                self.fc.weight.fill_(1.0)
                self.fc.bias.fill_(0.0)

        def forward(self, x):
            return {"logits": self.fc(x), "aux": x}

    m1 = BinaryDictModel()
    with caliper.watch(m1, activations=False, groups=False):
        replies = []
        eval_env.eval_service.submit(_eval_request(torch.ones(1, 3)), lambda *a: replies.append(a))
        eval_env.eval_service.step(1)
        assert replies[0][0] == "ok"
        assert replies[0][1]["prediction"] == 1
        assert _publish._TENSORS["eval.output"].dtype == torch.float32
        assert _publish._TENSORS["eval.probs"].dtype == torch.float32
        assert math.isclose(_publish._TENSORS["eval.probs"].item(), torch.sigmoid(torch.tensor(3.0)).item(), rel_tol=1e-5)

    # 2. Already-normalized softmax output is not double-softmaxed
    class SoftmaxModel(nn.Module):
        def __init__(self):
            super().__init__()
            self.fc = nn.Linear(4, 4, bias=False)
            with torch.no_grad():
                self.fc.weight.copy_(torch.eye(4))

        def forward(self, x):
            return F.softmax(self.fc(x), dim=-1)

    m2 = SoftmaxModel()
    with caliper.watch(m2, activations=False, groups=False):
        x = torch.tensor([[0.0, 2.0, 0.0, 0.0]])
        replies = []
        eval_env.eval_service.submit(_eval_request(x), lambda *a: replies.append(a))
        eval_env.eval_service.step(1)
        expected = F.softmax(x, dim=-1)
        assert torch.allclose(_publish._TENSORS["eval.probs"], expected, atol=1e-5)
        assert replies[0][1]["prediction"] == 1

    # 3. Model with >60 leaf modules caps eval sources at <= 64
    class DeepNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.layers = nn.ModuleList([nn.Linear(4, 4) for _ in range(70)])

        def forward(self, x):
            for layer in self.layers:
                x = layer(x)
            return x

    m3 = DeepNet()
    with caliper.watch(m3, activations=False, groups=False):
        replies = []
        eval_env.eval_service.submit(_eval_request(torch.ones(1, 4)), lambda *a: replies.append(a))
        eval_env.eval_service.step(1)
        assert replies[0][0] == "ok"
        assert len(replies[0][1]["sources"]) == 64  # input, output, probabilities, paired classification + 60 acts
        assert len(replies[0][1]["sources"]) <= 64


def test_single_sample_views_survive_batch_evaluation(eval_env):
    model = MnistNet()
    with caliper.watch(model, activations=False, groups=False):
        replies = []
        single = torch.linspace(-0.4, 2.5, 784).reshape(1, 1, 28, 28)
        eval_env.eval_service.submit(_eval_request(single), lambda *a: replies.append(a))
        eval_env.eval_service.step(1)
        assert replies[-1][0] == "ok"
        names = [
            "input", "output", "probs", "classification", "conv1.act", "conv2.act",
            "dropout1.act", "dropout2.act", "fc1.act", "fc2.act",
        ]
        kept = {name: _publish._TENSORS[f"eval.single.{name}"].clone() for name in names}
        assert not any(name.startswith("eval.single.") for name in replies[-1][1]["sources"])

        batch = torch.cat((single, torch.full_like(single, 1.75)))
        eval_env.eval_service.submit(_eval_request(batch), lambda *a: replies.append(a))
        eval_env.eval_service.step(2)
        assert replies[-1][0] == "ok"
        assert _publish._TENSORS["eval.classification"].shape == (2, 795)
        for name, expected in kept.items():
            assert torch.equal(_publish._TENSORS[f"eval.single.{name}"], expected)


def test_paused_eval_immediate_snapshots_and_mnist_net(eval_env):
    torch.manual_seed(7)
    model = MnistNet()
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    # Exact watch call from sdk/python/caliper/examples/mnist.py
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    server = caliper._server
    assert server is not None

    stop = threading.Event()
    progress = threading.Condition()
    train_steps = 0
    train_error = None

    def loop():
        nonlocal train_steps
        while not stop.is_set():
            x = torch.randn(4, 1, 28, 28)
            y = torch.randint(0, 10, (4,))
            out = model(x)
            loss = F.nll_loss(out, y)
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            optimizer.step()
            with progress:
                train_steps += 1
                progress.notify_all()

    def train():
        nonlocal train_error
        try:
            loop()
        except BaseException as e:            # noqa: BLE001
            # The viewer waits for steps and messages that cannot come now. The end of its connection ends each wait.
            with progress:
                train_error = e
                progress.notify_all()
            server.close()

    thread = threading.Thread(target=train, daemon=True)

    async def go():
        async with Viewer(server, EVAL_CAPS) as v:
            assert w.CAP_INTERPRETATION in v.welcome.capabilities
            thread.start()
            await v.state(lambda m: m.run["state"] == "running")
            # The run is running from the checkpoint before its first update. A pause there holds step 0.
            await until(progress, lambda: train_error is not None or train_steps >= 1)

            # Pause training and confirm step stops advancing.
            pause_reply = await v.control("pause")
            assert pause_reply.status == "ok"
            paused_state = await v.state(lambda m: m.run["state"] == "paused")
            paused_step = paused_state.run["step"]
            assert isinstance(paused_step, int) and paused_step >= 1
            steps_at_pause = train_steps

            # Send FIRST run.eval while paused (before eval.* views exist yet).
            x1 = torch.linspace(-0.4, 2.5, 784, dtype=torch.float32).reshape(1, 1, 28, 28)
            rid1 = 101
            await v.send(w.Control(rid1, "interpret", interpretation=_eval_request(x1)))
            q1 = await v.expect(w.ControlReply, lambda m: m.request_id == rid1)
            assert q1.status == "queued"
            r1 = await v.expect(w.ControlReply, lambda m: m.request_id == rid1 and m.status != "queued")
            assert r1.status == "ok", r1.error
            assert r1.result["step"] == paused_step
            assert r1.result["input_shape"] == [1, 1, 28, 28]
            assert r1.result["output_shape"] == [1, 10]
            assert isinstance(r1.result["prediction"], int) and 0 <= r1.result["prediction"] <= 9
            expected_sources = [
                "eval.input", "eval.output", "eval.probs", "eval.classification",
                "eval.conv1.act", "eval.conv2.act", "eval.dropout1.act",
                "eval.dropout2.act", "eval.fc1.act", "eval.fc2.act",
            ]
            assert r1.result["sources"] == expected_sources

            # Verify eval.probs sums to 1.0 despite MnistNet returning F.log_softmax.
            probs1 = _publish._TENSORS["eval.probs"]
            assert probs1.shape == (1, 10)
            assert float(probs1.sum().item()) == pytest.approx(1.0, abs=1e-5)

            # Wait for VIEWS listing eval.* and subscribe to key views while still paused.
            wanted = ["eval.input", "eval.output", "eval.probs", "eval.classification", "eval.conv1.act", "eval.conv2.act"]
            await v.expect(w.Views, lambda m: set(wanted) <= {entry["name"] for entry in m.views})
            sub_ids = {name: i + 1 for i, name in enumerate(wanted)}
            for name, sid in sub_ids.items():
                await v.send(w.Subscribe(sid, name, 200 + sid, max_rate=1000.0))
                vr = await v.expect(w.ViewReply, lambda m, s=sid: m.sub == s)
                assert vr.error is None, vr.error

            # First snapshots arrive immediately via subscription republish without advancing step.
            first_snaps = {}
            for name, sid in sub_ids.items():
                first_snaps[name] = await v.expect(w.Snapshot, lambda m, s=sid: m.sub == s)
            assert first_snaps["eval.input"].data.shape == (28, 28)
            assert first_snaps["eval.output"].data.shape == (1, 10)
            assert first_snaps["eval.probs"].data.shape == (1, 10)
            paired = first_snaps["eval.classification"].data.array()
            assert paired.shape == (1, 795)
            np.testing.assert_array_equal(paired[:, 1:785], x1.reshape(1, -1).numpy())
            np.testing.assert_allclose(paired[:, 785:], probs1.numpy(), rtol=0, atol=1e-7)
            assert float(first_snaps["eval.probs"].data.array().sum()) == pytest.approx(1.0, abs=1e-5)

            # Verify conv1 and conv2 tiled mosaics untile cleanly with zero NaNs.
            conv1_untiled = _untile(first_snaps["eval.conv1.act"])
            assert conv1_untiled.shape == (32, 26, 26)
            assert np.isfinite(conv1_untiled).all()
            conv2_untiled = _untile(first_snaps["eval.conv2.act"])
            assert conv2_untiled.shape == (64, 24, 24)
            assert np.isfinite(conv2_untiled).all()
            assert eval_env.n == paused_step and train_steps == steps_at_pause

            # Send SECOND run.eval while already subscribed & paused: measure end-to-end latency.
            x2 = torch.full((1, 1, 28, 28), 1.75, dtype=torch.float32)
            t0 = time.perf_counter()
            rid2 = 102
            await v.send(w.Control(rid2, "interpret", interpretation=_eval_request(x2)))
            q2 = await v.expect(w.ControlReply, lambda m: m.request_id == rid2)
            assert q2.status == "queued"
            r2 = await v.expect(w.ControlReply, lambda m: m.request_id == rid2 and m.status != "queued")
            assert r2.status == "ok", r2.error
            second_snaps = {}
            for name, sid in sub_ids.items():
                prev_seq = first_snaps[name].seq
                second_snaps[name] = await v.expect(
                    w.Snapshot, lambda m, s=sid, ps=prev_seq: m.sub == s and m.seq > ps
                )
            paused_ms = (time.perf_counter() - t0) * 1000.0
            assert np.allclose(second_snaps["eval.input"].data.array(), 1.75, atol=1e-5)

            # Verify conv1 untiled activations match a clean forward pass of conv1 on x2.
            with torch.no_grad():
                expected_conv1 = model.conv1(x2)[0].numpy()
            assert np.allclose(_untile(second_snaps["eval.conv1.act"]), expected_conv1, atol=1e-5)
            assert eval_env.n == paused_step and train_steps == steps_at_pause

            # Measure single-eval round-trip latency across 10 calls on MNIST Net.
            latencies_ms = []
            for k in range(10):
                xk = torch.full((1, 1, 28, 28), 0.1 * k, dtype=torch.float32)
                rid = 200 + k
                t_start = time.perf_counter()
                await v.send(w.Control(rid, "interpret", interpretation=_eval_request(xk)))
                await v.expect(w.ControlReply, lambda m, r=rid: m.request_id == r and m.status == "queued")
                rep = await v.expect(w.ControlReply, lambda m, r=rid: m.request_id == r and m.status != "queued")
                latencies_ms.append((time.perf_counter() - t_start) * 1000.0)
                assert rep.status == "ok"
            median_ms = statistics.median(latencies_ms)
            print(f"\nMNIST Net paused run.eval round-trip: median={median_ms:.2f} ms, "
                  f"paused_with_5_snapshots={paused_ms:.2f} ms")

            # Unregistered interpretation method still returns interpret.unsupported without [interp].
            await v.send(w.Control(300, "interpret", interpretation={
                "version": 1, "method": "trace.status", "params": {}
            }))
            unsup = await v.expect(w.ControlReply, lambda m: m.request_id == 300)
            assert unsup.status == "error" and unsup.error["code"] == "interpret.unsupported"

            assert (await v.control("resume")).status == "ok"
            await until(progress, lambda: train_error is not None or train_steps > steps_at_pause + 2)

    try:
        run(go())
    finally:
        stop.set()
        eval_env._release()
        if thread.is_alive():
            thread.join()
        handle.remove()
        if train_error is not None:
            raise train_error


def test_readonly_viewer_can_run_eval_and_rgb_input_tiles(eval_env):
    class RgbNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.conv = nn.Conv2d(3, 4, 3, padding=1)
            self.fc = nn.Linear(4 * 8 * 8, 3)

        def forward(self, x):
            return self.fc(F.relu(self.conv(x)).flatten(1))

    model = RgbNet()
    server = caliper.serve(port=0, control=False)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        async def go():
            async with Viewer(server, EVAL_CAPS) as v:
                assert v.welcome.control is False
                assert w.CAP_INTERPRETATION in v.welcome.capabilities

                rgb = torch.randn(1, 3, 8, 8)
                await v.send(w.Control(1, "interpret", interpretation=_eval_request(rgb)))
                q = await v.expect(w.ControlReply, lambda m: m.request_id == 1)
                assert q.status == "queued"

                # Step on run thread executes eval even on read-only server.
                caliper.step()
                r = await v.expect(w.ControlReply, lambda m: m.request_id == 1 and m.status != "queued")
                assert r.status == "ok", r.error
                assert r.result["input_shape"] == [1, 3, 8, 8]

                await v.expect(w.Views, lambda m: "eval.input" in {e["name"] for e in m.views})
                await v.send(w.Subscribe(1, "eval.input", 11))
                await v.expect(w.ViewReply, lambda m: m.sub == 1)
                caliper.step()
                snap = await v.expect(w.Snapshot, lambda m: m.sub == 1)
                untiled = _untile(snap)
                assert untiled.shape == (3, 8, 8)
                assert np.allclose(untiled, rgb[0].numpy(), atol=1e-5)

        run(go())
    finally:
        handle.remove()
        server.close()


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
def test_native_handshake_tracks_watch_eval_capability(monkeypatch):
    from websockets.sync.client import connect
    from caliper._net_native import NativeServer

    caliper.close()
    monkeypatch.setenv(CALIPER_SESSION, "0")
    owner = C.Controls()
    monkeypatch.setattr(C, "CONTROLS", owner)
    monkeypatch.setattr(caliper, "_CTL", owner)
    server = NativeServer(port=0)

    def announced():
        with connect(server.stream_url, open_timeout=None, close_timeout=None, compression=None) as ws:
            ws.send(w.encode(w.Hello("viewer", EVAL_CAPS, {"name": "test", "version": "0"})))
            welcome = w.decode(ws.recv())
            assert isinstance(welcome, w.Welcome)
            return w.CAP_INTERPRETATION in welcome.capabilities

    try:
        assert not announced()
        m1 = nn.Linear(4, 2)
        h1 = caliper.watch(m1, activations=False, groups=False)
        try:
            assert announced()
            m2 = nn.Linear(4, 2)
            h2 = caliper.watch(m2, activations=False, groups=False)
            try:
                assert announced()
                h1.remove()
                assert announced(), "removing superseded watch must keep current eval capability"
            finally:
                h2.remove()
        finally:
            h1.remove()
        assert not announced()
    finally:
        server.close()
        caliper.close()


def test_watch_handle_hook_count_and_3d_shapes(eval_env):
    class ThreeLayerNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.conv1 = nn.Conv2d(1, 6, 3, padding=1)
            self.fc1 = nn.Linear(6 * 8 * 8, 16)
            self.fc2 = nn.Linear(16, 3)

        def forward(self, x):
            x = F.max_pool2d(F.relu(self.conv1(x)), 2)
            return self.fc2(F.relu(self.fc1(x.flatten(1))))

    net = ThreeLayerNet()
    h = caliper.watch(net, activations=True, gradients=True)
    try:
        # 3 activation forward hooks + 3 intervention shape hooks;
        # 3 activation + 3 grad + inference capabilities + programs + interventions handles.
        assert sum(len(m._forward_hooks) for m in net.modules()) == 6
        assert len(h) == 9
    finally:
        h.remove()
    assert sum(len(m._forward_hooks) for m in net.modules()) == 0

    # 3-D (B, P, F) sequence layer activation and 3-D (C, H, W) inputs
    class SeqNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.proj = nn.Linear(4, 6)
            self.out = nn.Linear(6, 3)

        def forward(self, x):
            h = self.proj(x)
            return self.out(h.mean(dim=1))

    fake = FakeTransport()
    route = caliper._attach_transport(fake, rate=0)
    seq_model = SeqNet()
    with caliper.watch(seq_model, activations=False, groups=False):
        replies = []
        eval_env.eval_service.submit(_eval_request(torch.randn(2, 5, 4)), lambda *a: replies.append(a))
        eval_env.eval_service.step(1)
        assert replies[0][0] == "ok"
        proj_pub = fake.last("eval.proj.act")
        assert proj_pub is not None
        assert tuple(proj_pub["payload"].shape) == (5, 6)
    caliper._detach_transport(route)


def test_coexistence_with_interpretation_service_and_ack_order(eval_env, monkeypatch):
    from caliper import _net_controls

    class StubInterp:
        def __init__(self):
            self.pending = False
            self.failure = None

        def submit(self, metadata, reply, *, acknowledge=None):
            return "ok", {"state": "idle", "method": metadata["method"]}

        def step(self, step=None):
            return 0

    sent_statuses = []
    acknowledged = threading.Event()
    original_send = _net_controls.ControlsPort._send

    def spy_send(port, link, frame):
        msg = w.decode(frame)
        original_send(port, link, frame)
        if isinstance(msg, w.ControlReply) and msg.op == "interpret":
            sent_statuses.append((msg.request_id, msg.status))
            if msg.request_id == 1 and msg.status == "queued":
                acknowledged.set()

    monkeypatch.setattr(_net_controls.ControlsPort, "_send", spy_send)

    model = nn.Sequential(nn.Linear(4, 3))
    eval_env.interpretation_service = StubInterp()
    server = caliper.serve(port=0)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        orig_submit = eval_env.eval_service.submit

        def submit_and_step(*args, **kwargs):
            res = orig_submit(*args, **kwargs)
            assert acknowledged.is_set(), "STATUS_QUEUED must be sent before step completes"
            worker = threading.Thread(target=eval_env.eval_service.step, args=(1,))
            worker.start()
            worker.join()
            return res

        monkeypatch.setattr(eval_env.eval_service, "submit", submit_and_step)

        async def go():
            async with Viewer(server, EVAL_CAPS) as v:
                assert w.CAP_INTERPRETATION in v.welcome.capabilities
                await v.send(w.Control(1, "interpret", interpretation=_eval_request(torch.ones(1, 4))))
                first = await v.expect(w.ControlReply, lambda m: m.request_id == 1)
                second = await v.expect(w.ControlReply, lambda m: m.request_id == 1)
                assert first.status == "queued"
                assert second.status == "ok" and second.result["output_shape"] == [1, 3]

                # Other methods still route to interpretation_service.
                await v.send(w.Control(2, "interpret", interpretation={
                    "version": 1, "method": "trace.status", "params": {}
                }))
                st_reply = await v.expect(w.ControlReply, lambda m: m.request_id == 2)
                assert st_reply.status == "ok" and st_reply.result == {"state": "idle", "method": "trace.status"}

        run(go())
        assert [s for rid, s in sent_statuses if rid == 1] == ["queued", "ok"]
        handle.remove()
        # interpretation_service is still attached, so CAP_INTERPRETATION remains announced.
        assert w.CAP_INTERPRETATION in _net_controls.capabilities(True)
    finally:
        handle.remove()
        eval_env.interpretation_service = None
        server.close()
    assert w.CAP_INTERPRETATION not in _net_controls.capabilities(True)


@pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")
def test_native_server_paused_eval_roundtrip(monkeypatch):
    caliper.close()
    monkeypatch.setenv(CALIPER_SESSION, "0")
    monkeypatch.setenv(CALIPER_NETIO, "1")
    owner = C.Controls()
    monkeypatch.setattr(C, "CONTROLS", owner)
    monkeypatch.setattr(caliper, "_CTL", owner)
    monkeypatch.setattr(C, "WAIT_POLL_S", 0.05)
    monkeypatch.setattr(caliper, "_auto_tried", False)
    _publish._clear()

    torch.manual_seed(11)
    model = MnistNet()
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    server = caliper._server
    assert server is not None
    assert type(server).__name__ == "NativeServer"

    stop = threading.Event()
    progress = threading.Condition()
    train_steps = 0

    def loop():
        nonlocal train_steps
        while not stop.is_set():
            x = torch.randn(4, 1, 28, 28)
            y = torch.randint(0, 10, (4,))
            loss = F.nll_loss(model(x), y)
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            optimizer.step()
            with progress:
                train_steps += 1
                progress.notify_all()

    thread = threading.Thread(target=loop, daemon=True)

    async def go():
        async with Viewer(server, EVAL_CAPS) as v:
            assert w.CAP_INTERPRETATION in v.welcome.capabilities
            thread.start()
            await v.state(lambda m: m.run["state"] == "running")
            # The run is running from the checkpoint before its first update. A pause there holds step 0.
            await until(progress, lambda: train_steps >= 1)

            pause_reply = await v.control("pause")
            assert pause_reply.status == "ok"
            paused_state = await v.state(lambda m: m.run["state"] == "paused")
            paused_step = paused_state.run["step"]
            assert isinstance(paused_step, int) and paused_step >= 1
            steps_at_pause = train_steps

            x1 = torch.linspace(-0.4, 2.5, 784, dtype=torch.float32).reshape(1, 1, 28, 28)
            await v.send(w.Control(1, "interpret", interpretation=_eval_request(x1)))
            q1 = await v.expect(w.ControlReply, lambda m: m.request_id == 1)
            assert q1.status == "queued"
            r1 = await v.expect(w.ControlReply, lambda m: m.request_id == 1 and m.status != "queued")
            assert r1.status == "ok", r1.error
            assert r1.result["step"] == paused_step
            assert r1.result["input_shape"] == [1, 1, 28, 28]
            assert r1.result["output_shape"] == [1, 10]

            wanted = ["eval.input", "eval.probs", "eval.conv1.act"]
            await v.expect(w.Views, lambda m: set(wanted) <= {entry["name"] for entry in m.views})
            sub_ids = {name: i + 1 for i, name in enumerate(wanted)}
            for name, sid in sub_ids.items():
                await v.send(w.Subscribe(sid, name, 100 + sid, max_rate=1000.0))
                vr = await v.expect(w.ViewReply, lambda m, s=sid: m.sub == s)
                assert vr.error is None, vr.error

            first_snaps = {}
            for name, sid in sub_ids.items():
                first_snaps[name] = await v.expect(w.Snapshot, lambda m, s=sid: m.sub == s)
            assert first_snaps["eval.input"].data.shape == (28, 28)
            assert first_snaps["eval.probs"].data.shape == (1, 10)
            assert float(first_snaps["eval.probs"].data.array().sum()) == pytest.approx(1.0, abs=1e-5)
            conv1_first = _untile(first_snaps["eval.conv1.act"])
            assert conv1_first.shape == (32, 26, 26)
            assert np.isfinite(conv1_first).all()

            x2 = torch.full((1, 1, 28, 28), 1.25, dtype=torch.float32)
            await v.send(w.Control(2, "interpret", interpretation=_eval_request(x2)))
            q2 = await v.expect(w.ControlReply, lambda m: m.request_id == 2)
            assert q2.status == "queued"
            r2 = await v.expect(w.ControlReply, lambda m: m.request_id == 2 and m.status != "queued")
            assert r2.status == "ok", r2.error
            assert r2.result["step"] == paused_step

            second_snaps = {}
            for name, sid in sub_ids.items():
                prev_seq = first_snaps[name].seq
                second_snaps[name] = await v.expect(
                    w.Snapshot, lambda m, s=sid, ps=prev_seq: m.sub == s and m.seq > ps
                )
            assert np.allclose(second_snaps["eval.input"].data.array(), 1.25, atol=1e-5)
            with torch.no_grad():
                expected_conv1 = model.conv1(x2)[0].numpy()
            assert np.allclose(_untile(second_snaps["eval.conv1.act"]), expected_conv1, atol=1e-5)
            assert owner.n == paused_step and train_steps == steps_at_pause

            assert (await v.control("resume")).status == "ok"
            await until(progress, lambda: train_steps > steps_at_pause + 1)

    try:
        run(go())
    finally:
        stop.set()
        owner._release()
        if thread.is_alive():
            thread.join()
        handle.remove()
        server.close()
        caliper.close()
        _publish._clear()
        _scene.forget(R.SCENE_NAME)


def test_unmodified_mnist_subprocess_paused_eval(tmp_path):
    pytest.importorskip("torchvision")
    from torchvision import datasets, transforms

    data_dir = pathlib.Path(
        os.environ.get(CALIPER_MNIST_DATA_DIR, str(pathlib.Path.home() / ".cache" / "caliper" / "mnist"))
    ).expanduser()
    raw_dir = data_dir / "MNIST" / "raw"
    required = (
        "train-images-idx3-ubyte",
        "train-labels-idx1-ubyte",
        "t10k-images-idx3-ubyte",
        "t10k-labels-idx1-ubyte",
    )
    if not all((raw_dir / fname).is_file() for fname in required):
        pytest.skip("offline MNIST cache is not available")

    transform = transforms.Compose([
        transforms.ToTensor(),
        transforms.Normalize(MNIST_MEAN, MNIST_STD),
    ])
    test_set = datasets.MNIST(root=str(data_dir), train=False, download=False, transform=transform)
    digit0 = test_set[0][0].unsqueeze(0).to(torch.float32)
    digit1 = test_set[1][0].unsqueeze(0).to(torch.float32)
    assert tuple(digit0.shape) == (1, 1, 28, 28)

    python_root = str(pathlib.Path(caliper.__file__).resolve().parent.parent)
    env = dict(os.environ)
    env["PYTHONPATH"] = (
        python_root + os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else python_root
    )
    env[CALIPER_MNIST_DATA_DIR] = str(data_dir)
    env[CALIPER_SESSION] = "0"
    env[CALIPER_DATA_DIR] = str(tmp_path)
    env["PYTHONUNBUFFERED"] = "1"
    env.pop(CALIPER_NETIO, None)

    proc = subprocess.Popen(
        [
            sys.executable, "-m", "caliper.examples.mnist",
            "--mode", "app",
            "--steps", "1",
            "--probe-size", "16",
            "--device", "cpu",
            # The pace holds the only step until the pause of the viewer ends the hold, and the
            # script waits for the viewer without a limit. Thus the run cannot end before the pause.
            # The viewer pauses only inside the hold (see below). Thus the hold ends at the pause.
            "--pace", "1e9",
            "--wait", "inf",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        env=env,
    )

    lines: list[str] = []
    serving: list[str] = []
    started = threading.Event()

    def _read_stdout():
        assert proc.stdout is not None
        for line in proc.stdout:
            lines.append(line)
            if line.startswith("stream "):
                serving.append(line)
                started.set()
        started.set()  # EOF also ends the wait for the stream.

    reader = threading.Thread(target=_read_stdout, daemon=True)
    reader.start()

    try:
        started.wait()
        if not serving:
            pytest.fail(f"mnist subprocess closed stdout before its stream:\n{''.join(lines)}")

        # The script wrote its control link into the stream file before it named the stream.
        record, = (tmp_path / "streams").glob("*.json")
        stream_url = json.loads(record.read_text())["stream_url"]

        async def go():
            async with Viewer(None, EVAL_CAPS, url=stream_url) as v:
                assert w.CAP_INTERPRETATION in v.welcome.capabilities
                running = await v.state(lambda m: m.run["state"] == "running")

                # A pause that arrives before the pause check of the checkpoint holds the run there.
                # The hold then starts after the resume, and the pace holds the step without an end.
                # A new value of lr applies at the next service of the run. The checkpoint serves the
                # run once, before its pause check. Thus the second of two new values applies inside
                # the hold, and the hold ends at the pause that follows it.
                lr = next(p for p in running.params if p["name"] == "lr")["value"]
                for value in (lr / 2, lr / 4):
                    assert (await v.control("set", name="lr", value=value)).status == "ok"
                    await v.state(lambda m, x=value: any(
                        p["name"] == "lr" and p["value"] == x and "pending" not in p
                        for p in m.params))

                pause_reply = await v.control("pause")
                assert pause_reply.status == "ok"
                paused_state = await v.state(lambda m: m.run["state"] == "paused")
                paused_step = paused_state.run["step"]
                assert paused_step == 0                  # the only update is not done yet

                await v.send(w.Control(1, "interpret", interpretation=_eval_request(digit0)))
                q1 = await v.expect(w.ControlReply, lambda m: m.request_id == 1)
                assert q1.status == "queued"
                r1 = await v.expect(w.ControlReply, lambda m: m.request_id == 1 and m.status != "queued")
                assert r1.status == "ok", r1.error
                assert r1.result["step"] == paused_step
                assert r1.result["input_shape"] == [1, 1, 28, 28]
                assert r1.result["output_shape"] == [1, 10]
                assert isinstance(r1.result["prediction"], int) and 0 <= r1.result["prediction"] <= 9

                wanted = ["eval.probs", "eval.conv1.act"]
                await v.expect(w.Views, lambda m: set(wanted) <= {entry["name"] for entry in m.views})
                sub_ids = {name: i + 1 for i, name in enumerate(wanted)}
                for name, sid in sub_ids.items():
                    await v.send(w.Subscribe(sid, name, 100 + sid, max_rate=1000.0))
                    vr = await v.expect(w.ViewReply, lambda m, s=sid: m.sub == s)
                    assert vr.error is None, vr.error

                first_snaps = {}
                for name, sid in sub_ids.items():
                    first_snaps[name] = await v.expect(w.Snapshot, lambda m, s=sid: m.sub == s)
                assert first_snaps["eval.probs"].data.shape == (1, 10)
                probs0 = first_snaps["eval.probs"].data.array()
                assert np.isfinite(probs0).all()
                assert float(probs0.sum()) == pytest.approx(1.0, abs=1e-5)
                conv1_0 = _untile(first_snaps["eval.conv1.act"])
                assert conv1_0.shape == (32, 26, 26)
                assert np.isfinite(conv1_0).all()

                # Run a second eval while still paused and verify updated snapshots without advancing step.
                await v.send(w.Control(2, "interpret", interpretation=_eval_request(digit1)))
                q2 = await v.expect(w.ControlReply, lambda m: m.request_id == 2)
                assert q2.status == "queued"
                r2 = await v.expect(w.ControlReply, lambda m: m.request_id == 2 and m.status != "queued")
                assert r2.status == "ok", r2.error
                assert r2.result["step"] == paused_step

                for name, sid in sub_ids.items():
                    prev_seq = first_snaps[name].seq
                    snap = await v.expect(
                        w.Snapshot, lambda m, s=sid, ps=prev_seq: m.sub == s and m.seq > ps
                    )
                    if name == "eval.probs":
                        assert float(snap.data.array().sum()) == pytest.approx(1.0, abs=1e-5)
                    else:
                        conv1_1 = _untile(snap)
                        assert conv1_1.shape == (32, 26, 26)
                        assert np.isfinite(conv1_1).all()

                # Ensure no CONTROLS message advanced the step while paused.
                controls_while_paused = [
                    m for m in v.inbox if isinstance(m, w.Controls) and m.run.get("state") == "paused"
                ]
                for ctl_msg in controls_while_paused:
                    assert ctl_msg.run.get("step") == paused_step

                assert (await v.control("resume")).status == "ok"

        run(go())
        rc = proc.wait()
        reader.join()
        output = "".join(lines)
        assert rc == 0, f"mnist exited with {rc}:\n{output}"
        assert "steps=1" in output, output
    finally:
        end_processes(proc)
        if reader.is_alive():
            reader.join()


def test_run_eval_binary_section_3x512x512_round_trip(eval_env):
    """A 3x512x512 RGB float32 input passes over Caliper Net v3.2 binary Section into PyTorch."""
    class TinyRgbNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.conv = nn.Conv2d(3, 4, kernel_size=3, stride=4, padding=1)
            self.pool = nn.AdaptiveAvgPool2d((1, 1))
            self.head = nn.Linear(4, 3)

        def forward(self, x):
            if x.ndim == 3:
                x = x.unsqueeze(0)
            h = F.relu(self.conv(x))
            return self.head(self.pool(h).flatten(1))

    torch.manual_seed(0)
    model = TinyRgbNet().eval()
    rgb = torch.linspace(-0.5, 0.5, 3 * 512 * 512, dtype=torch.float32).reshape(3, 512, 512)
    sec = w.Section.from_array("input", rgb.numpy())
    req = {
        "version": 1,
        "method": protocol.EVAL_METHOD,
        "params": {"shape": [3, 512, 512], "section": "input"},
    }
    assert protocol.request(req, section=sec)
    ctl_msg = w.Control(42, "interpret", interpretation=req, eval_section=sec)
    decoded_msg = w.decode(w.encode(ctl_msg))
    assert decoded_msg.interpretation == req
    assert decoded_msg.eval_section is not None
    assert decoded_msg.eval_section.shape == (3, 512, 512)
    assert len(decoded_msg.eval_section.data) == 3 * 512 * 512 * 4

    server = caliper.serve(port=0)
    handle = caliper.watch(model, activations=False, groups=False)
    try:
        async def go():
            async with Viewer(server, EVAL_CAPS) as v:
                await v.send(ctl_msg)
                ack = await v.expect(w.ControlReply, lambda m: m.request_id == 42)
                assert ack.status == "queued"
                eval_env.eval_service.step(1)
                done = await v.expect(w.ControlReply, lambda m: m.request_id == 42)
                assert done.status == "ok"
                assert done.result["output_shape"] == [1, 3]

        run(go())
    finally:
        handle.remove()
        server.close()


def test_grayscale_batch_input_view_retains_every_sample():
    from caliper._watch_eval import _format_input_for_show

    batch = torch.arange(3 * 28 * 28, dtype=torch.float32).reshape(3, 1, 28, 28)
    view, options = _format_input_for_show(batch)
    assert view.shape == (3, 28, 28)
    assert torch.equal(view, batch[:, 0])
    assert options == {"dims": ("sample", "height", "width"), "data_view": {"tile": "sample"}}
    single, options = _format_input_for_show(batch[:1])
    assert single.shape == (28, 28)
    assert torch.equal(single, batch[0, 0])
    assert options == {}


def test_classification_snapshot_pairs_inputs_scores_and_model_step():
    x = torch.arange(3 * 784, dtype=torch.float32).reshape(3, 1, 28, 28)
    probabilities = torch.softmax(torch.arange(30, dtype=torch.float32).reshape(3, 10), dim=1)
    result = WE._classification_snapshot(x, probabilities, 123)
    assert result.shape == (3, 795)
    assert torch.equal(result[:, 0], torch.full((3,), 123.0))
    assert torch.equal(result[:, 1:785], x.reshape(3, -1))
    assert torch.equal(result[:, 785:], probabilities)
    assert WE._classification_snapshot(x, None, 123) is None
    assert WE._classification_snapshot(x, probabilities[:1], 123) is None
    assert torch.equal(WE._classification_snapshot(x, probabilities, None)[:, 0], torch.full((3,), -1.0))


@pytest.mark.parametrize("sender", [
    "python",
    pytest.param("native", marks=pytest.mark.skipif(not NATIVE, reason="caliper._netio is not built")),
])
def test_full_occlusion_sender_negotiation_and_refusal(eval_env, monkeypatch, sender):
    from websockets.exceptions import ConnectionClosed

    from caliper.interp._service import register_service, unregister_service

    monkeypatch.setenv(CALIPER_NETIO, "1" if sender == "native" else "0")
    other_service = register_service(controls=eval_env)
    server = caliper.serve(port=0)
    feature = w.CAP_EVAL_FULL_OCCLUDE
    caps = EVAL_CAPS + [feature, w.CAP_TIMELINES]
    ink = torch.zeros((1, 1, 28, 28))
    request = _scores_request(ink, reply="full", key="stroke", eval_id="a" * 32,
                              expand={"occlude": {"size": 6, "stride": 1, "fill": 0}})
    view = "eval.own1.stroke"

    async def check_caps(viewer, enabled):
        sessions = await viewer.expect(w.Sessions)
        assert w.CAP_INTERPRETATION in viewer.welcome.capabilities
        assert (feature in viewer.welcome.capabilities) == enabled
        assert (feature in sessions.sessions[0]["capabilities"]) == enabled

    async def pair(viewer, rid, metadata, section=None):
        await viewer.send(w.Control(rid, "interpret", interpretation=metadata, eval_section=section))
        return await viewer.expect(w.ControlReply, lambda msg: msg.request_id == rid)

    def assert_refused(reply):
        assert reply.status == "error"
        assert reply.error["code"] == "interpret.unsupported"

    async def go():
        async with Viewer(server, caps) as before:
            await check_caps(before, False)
            handle = caliper.watch(MnistNet(), activations=False, groups=False)
            try:
                service = eval_env.eval_service
                with eval_env.lock:
                    eval_env.state = C.RUN_RUNNING
                assert_refused(await pair(before, 1, request))
                async with Viewer(server, caps) as current, Viewer(server, EVAL_CAPS) as legacy:
                    await check_caps(current, True)
                    await check_caps(legacy, False)
                    assert_refused(await pair(legacy, 2, request))
                    ordinary = _eval_request(ink)
                    assert (await pair(legacy, 3, ordinary)).status == "queued"
                    assert service.step(18) == 1
                    assert (await legacy.expect(w.ControlReply, lambda msg: msg.request_id == 3)).status == "ok"

                    malformed = {**request, "params": {**request["params"], "tag": -1}}
                    await current.ws.send(w.encode_frame(w.MsgType.CONTROL, {
                        "request_id": 4, "op": "interpret", "interpretation": malformed,
                    }))
                    error = await current.expect(w.Error)
                    assert (error.in_reply_to, error.request_id, error.fatal) == (w.MsgType.CONTROL, 4, False)
                    assert not service.pending

                    legacy_failures = (
                        ({"op": "pause"}, "missing 'request_id'"),
                        ({"request_id": 8, "op": "interpret"}, "missing 'interpretation'"),
                        ({"request_id": 9, "op": "pause", "interpretation": request},
                         "interpretation requires op interpret"),
                    )
                    for meta, message in legacy_failures:
                        await current.ws.send(w.encode_frame(w.MsgType.CONTROL, meta))
                        assert await current.expect(w.Error) == w.Error(w.ERR_BAD_REQUEST, message)

                    assert (await pair(current, 5, request)).status == "queued"
                    assert service.step(19) == 1
                    first = await current.expect(w.ControlReply, lambda msg: msg.request_id == 5)
                    assert first.status == "ok" and first.result["eval_id"] == "a" * 32
                    await current.expect(w.Views, lambda msg: any(e["name"] == view for e in msg.views))
                    await current.send(w.Subscribe(1, view, 20))
                    assert (await current.expect(w.ViewReply, lambda msg: msg.sub == 1)).error is None

                    section_id = "b" * 32
                    params = {**request["params"], "eval_id": section_id, "section": "input"}
                    del params["data_b64"]
                    section = w.Section.from_array("input", ink.numpy())
                    assert (await pair(current, 6, {**request, "params": params}, section)).status == "queued"
                    assert service.step(20) == 1
                    result = await current.expect(w.ControlReply, lambda msg: msg.request_id == 6)
                    assert result.status == "ok" and result.result["eval_id"] == section_id

                    def header(snapshot):
                        data = snapshot.data.array().flatten()
                        return json.loads(bytes(data[1:1 + int(data[0])].astype(np.uint8)))

                    snapshot = await current.expect(w.Snapshot, lambda msg: msg.sub == 1
                                                    and header(msg)["id"] == section_id)
                    frame = header(snapshot)
                    assert frame["step"] == result.result["step"] == 20
                    assert dict(frame["views"])["occlusion"] == [530, 12]

                    async with Viewer(server, caps) as rejected:
                        await rejected.ws.send(w.encode_frame(w.MsgType.CONTROL, {
                            "request_id": True, "op": "interpret", "interpretation": malformed,
                        }))
                        with pytest.raises(ConnectionClosed) as closed:
                            await rejected.expect(w.Error)
                        assert closed.value.rcvd.code == w.CLOSE_PROTOCOL_ERROR
                    await current.send(w.Ping(42))
                    await current.expect(w.Pong, lambda msg: msg.nonce == 42)

                    service.close()
                    assert_refused(await pair(current, 7, request))
                    async with Viewer(server, caps) as after:
                        await check_caps(after, False)
            finally:
                handle.remove()

    try:
        run(go())
    finally:
        unregister_service(other_service, controls=eval_env)
