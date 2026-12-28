"""An evaluation of a watched model leaves the state of the run as it was."""
from __future__ import annotations

import math
import statistics
import time

import pytest
import torch
import torch.nn as nn
import torch.nn.functional as F
from test_dataview import FakeTransport
from watch_eval_cases import _eval_request
from watch_eval_cases import eval_env as eval_env

import caliper
from caliper import _ablate, _programs, _publish
from caliper import _controls as C
from caliper._adapter import TORCH
from caliper.examples.mnist import Net as MnistNet


class MixedStateModel(nn.Module):
    def __init__(self):
        super().__init__()
        self.encoder = nn.Sequential(
            nn.Conv2d(1, 4, 3, padding=1),
            nn.BatchNorm2d(4),
            nn.ReLU(),
        )
        self.drop = nn.Dropout(0.5)
        self.head = nn.Linear(4 * 8 * 8, 5)

    def forward(self, x):
        h = self.encoder(x)
        h = self.drop(h)
        return self.head(h.flatten(1))


def test_strict_readonly_isolation(eval_env):
    torch.manual_seed(123)
    model = MixedStateModel()
    optimizer = torch.optim.Adam(model.parameters(), lr=1e-2)

    # Set mixed train/eval modes: encoder stays eval, batchnorm + drop + head stay train.
    model.train()
    model.encoder[0].eval()

    fake = FakeTransport()
    route = caliper._attach_transport(fake, rate=0)
    handle = caliper.watch(model, optimizer, activations=True, groups=False)
    try:
        # Run 2 real training steps so optimizer state, BN stats, grads, and views are populated.
        for _ in range(2):
            train_x = torch.randn(4, 1, 8, 8)
            out = model(train_x)
            loss = out.square().mean()
            optimizer.zero_grad()
            loss.backward()
            optimizer.step()

        # Run one more backward pass without optimizer.step() to leave live .grad tensors.
        train_x = torch.randn(4, 1, 8, 8)
        loss = model(train_x).square().mean()
        optimizer.zero_grad()
        loss.backward()
        assert caliper.flush(timeout=math.inf) == 0

        # Arm scene color recording and install an active ablation hook + shape recorder.
        handle._run.armed = True
        handle._run.means = [None] * len(handle._run.means)
        ablation = _ablate.ablate(model, "encoder.0")
        shapes_before = dict(_ablate._shapes.get(model, {}))
        record_off = _ablate.record_shapes(model)
        _ablate._shapes[model].clear()
        _ablate._shapes[model].update(shapes_before)

        # Snapshot every piece of mutable state before run.eval.
        modes_before = [(n, m.training) for n, m in model.named_modules()]
        bn = model.encoder[1]
        bn_mean_before = bn.running_mean.clone()
        bn_var_before = bn.running_var.clone()
        bn_tracked_before = bn.num_batches_tracked.clone()
        params_before = {n: p.detach().clone() for n, p in model.named_parameters()}
        grads_before = {n: p.grad.detach().clone() for n, p in model.named_parameters()}
        opt_state_before = {
            k: {sk: sv.clone() if isinstance(sv, torch.Tensor) else sv for sk, sv in v.items()}
            for k, v in optimizer.state_dict()["state"].items()
        }
        loss_count_before = TORCH.loss[0]
        loss_val_before = TORCH.loss[1].clone()
        train_act_updates_before = len([p for p in fake.published if p["name"] == "head.act"])
        hooks_before = sum(len(m._forward_hooks) for m in model.modules())

        # Capture RNG stream reference before run.eval.
        rng_snapshot = torch.random.get_rng_state()
        expected_rand = torch.randn(12)
        torch.random.set_rng_state(rng_snapshot)

        # Submit and execute run.eval twice on the same input (verifies deterministic Dropout).
        eval_x = torch.randn(1, 1, 8, 8)
        torch.random.set_rng_state(rng_snapshot)

        replies = []
        svc = eval_env.eval_service
        assert svc is not None
        svc.submit(_eval_request(eval_x), lambda *args: replies.append(args))
        assert svc.step(eval_env.n) == 1
        out_first = _publish._TENSORS["eval.output"].clone()

        svc.submit(_eval_request(eval_x), lambda *args: replies.append(args))
        assert svc.step(eval_env.n) == 1
        out_second = _publish._TENSORS["eval.output"].clone()

        assert len(replies) == 2
        assert replies[0][0] == "ok" and replies[1][0] == "ok"
        assert torch.equal(out_first, out_second)
        assert ablation.calls == 0

        # Verify 100% state preservation BEFORE running any reference forward pass.
        assert [(n, m.training) for n, m in model.named_modules()] == modes_before
        assert torch.equal(bn.running_mean, bn_mean_before)
        assert torch.equal(bn.running_var, bn_var_before)
        assert torch.equal(bn.num_batches_tracked, bn_tracked_before)
        for n, p in model.named_parameters():
            assert torch.equal(p.detach(), params_before[n])
            assert torch.equal(p.grad.detach(), grads_before[n])
        for k, state in optimizer.state_dict()["state"].items():
            for sk, sv in state.items():
                ref = opt_state_before[k][sk]
                if isinstance(sv, torch.Tensor):
                    assert torch.equal(sv, ref)
                else:
                    assert sv == ref
        assert TORCH.loss[0] == loss_count_before
        assert torch.equal(TORCH.loss[1], loss_val_before)
        assert torch.equal(torch.randn(12), expected_rand)
        assert len([p for p in fake.published if p["name"] == "head.act"]) == train_act_updates_before
        assert all(m is None for m in handle._run.means)
        assert dict(_ablate._shapes.get(model, {})) == shapes_before
        assert sum(len(m._forward_hooks) for m in model.modules()) == hooks_before

        # Verify output matches clean unablated eval forward (ablation was suspended).
        with _ablate.suspend(model), torch.no_grad():
            saved = [(m, m.training) for m in model.modules()]
            model.eval()
            ref_out = model(eval_x)
            for m, was in saved:
                m.train(was)
        assert torch.allclose(out_first, ref_out, atol=1e-6)
        assert ablation.calls == 0

        ablation()
        record_off()
    finally:
        handle.remove()
        caliper._detach_transport(route)


def test_shared_submodule_training_mode_preserved(eval_env):
    class Branch(nn.Module):
        def __init__(self, shared: nn.Module):
            super().__init__()
            self.shared = shared
            self.proj = nn.Linear(4, 4)

        def forward(self, x):
            return self.proj(self.shared(x))

    class SharedSubmoduleNet(nn.Module):
        def __init__(self):
            super().__init__()
            self.shared = nn.Dropout(0.5)
            self.first = Branch(self.shared)
            self.second = Branch(self.shared)

        def forward(self, x):
            return self.first(x) + self.second(x)

    model = SharedSubmoduleNet()
    model.train()
    model.shared.eval()
    assert model.training is True
    assert model.first.training is True
    assert model.second.training is True
    assert model.shared.training is False

    modes_before = [(m, m.training) for m in model.modules()]
    with caliper.watch(model, activations=False, groups=False):
        replies = []
        eval_env.eval_service.submit(_eval_request(torch.ones(1, 4)), lambda *a: replies.append(a))
        assert eval_env.eval_service.step(1) == 1
        assert replies[0][0] == "ok"

    assert model.shared.training is False
    assert [(m, m.training) for m in model.modules()] == modes_before


def test_paused_eval_does_not_mutate_programs_cadence(eval_env, monkeypatch):
    model = nn.Sequential(nn.Linear(4, 3))
    with caliper.watch(model, activations=False, groups=False):
        with eval_env.lock:
            eval_env.state = C.RUN_PAUSED
        at_step_calls = []
        monkeypatch.setattr(_programs, "ACTIVE", True)
        monkeypatch.setattr(_programs, "at_step", lambda *a, **kw: at_step_calls.append((a, kw)))
        state_step_before = _programs._STATE["step"]
        state_pass_before = _programs._STATE["pass"]

        replies = []
        eval_env.eval_service.submit(_eval_request(torch.ones(1, 4)), lambda *a: replies.append(a))
        assert eval_env.eval_service.step(5) == 1
        assert replies[0][0] == "ok"
        assert replies[0][1]["step"] == 5
        assert at_step_calls == []
        assert _programs._STATE["step"] == state_step_before
        assert _programs._STATE["pass"] == state_pass_before


@pytest.mark.gpu
@pytest.mark.skipif(not torch.backends.mps.is_available(), reason="no MPS device")
def test_mnist_net_on_mps_preserves_rng_and_publishes(eval_env):
    torch.manual_seed(0)
    device = torch.device("mps")
    model = MnistNet().to(device)
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    handle = caliper.watch(model, optimizer, activations=False, groups=False)
    try:
        x_train = torch.randn(4, 1, 28, 28, device=device)
        y_train = torch.randint(0, 10, (4,), device=device)
        loss = F.nll_loss(model(x_train), y_train)
        optimizer.zero_grad(set_to_none=True)
        loss.backward()
        optimizer.step()

        mps_rng_before = torch.mps.get_rng_state()
        expected = torch.randn(8, device=device)
        torch.mps.set_rng_state(mps_rng_before)

        x_eval = torch.randn(1, 1, 28, 28)
        svc = eval_env.eval_service
        replies = []
        # Warm up once, then measure median of 10 evals on MPS.
        svc.submit(_eval_request(x_eval), lambda *a: replies.append(a))
        svc.step(eval_env.n)
        assert replies[-1][0] == "ok"
        assert _publish._TENSORS["eval.probs"].device.type == "mps"
        assert float(_publish._TENSORS["eval.probs"].sum().item()) == pytest.approx(1.0, abs=1e-5)
        assert torch.equal(torch.randn(8, device=device), expected)

        times_ms = []
        for _ in range(10):
            t0 = time.perf_counter()
            svc.submit(_eval_request(x_eval), lambda *a: replies.append(a))
            svc.step(eval_env.n)
            torch.mps.synchronize()
            times_ms.append((time.perf_counter() - t0) * 1000.0)
        print(f"\nMNIST Net MPS direct eval latency: median={statistics.median(times_ms):.2f} ms")
    finally:
        handle.remove()
