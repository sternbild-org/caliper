"""Run the script control examples on one thread with an isolated control registry."""

import pytest
import torch
from test_controls import Fake, ctl  # noqa: F401 (fixture)

import caliper
from caliper import _controls


def test_checkpoint_applies_the_rate_and_clips_the_gradient(ctl):
    model = torch.nn.Linear(2, 1, bias=False)
    optimizer = torch.optim.Adadelta(model.parameters())
    # A 3-4-5 vector distinguishes a change in length from a change in direction.
    model.weight.grad = torch.tensor([[3.0, 4.0]])

    # --8<-- [start:parameters]
    lr = caliper.param("lr", 1.0, min=1e-3, max=10.0, log=True, help="Adadelta rate")
    clip_norm = caliper.param("clip_norm", 1.0, min=0.1, max=10.0)
    use_clip = caliper.param("clip_grads", False)
    # --8<-- [end:parameters]

    lr.set(0.5)
    use_clip.set(True)

    # --8<-- [start:checkpoint]
    caliper.step()
    for group in optimizer.param_groups:
        group["lr"] = lr.value
    if use_clip.value:
        torch.nn.utils.clip_grad_norm_(model.parameters(), clip_norm.value)
    # --8<-- [end:checkpoint]

    assert optimizer.param_groups[0]["lr"] == 0.5
    torch.testing.assert_close(model.weight.grad, torch.tensor([[0.6, 0.8]]))


def test_actions_save_the_weights_and_request_a_stop(ctl, tmp_path, monkeypatch):
    global stop_requested
    monkeypatch.chdir(tmp_path)
    model = torch.nn.Linear(1, 1)

    # --8<-- [start:actions]
    stop_requested = False

    @caliper.action("save checkpoint", help="Save MNIST Net weights")
    def save_checkpoint():
        torch.save(model.state_dict(), "mnist_net.pt")
        return "saved mnist_net.pt"

    @caliper.action("stop run", help="Finish after the current batch")
    def request_stop():
        global stop_requested
        stop_requested = True
        return "stopping after checkpoint"
    # --8<-- [end:actions]

    save_checkpoint()
    torch.testing.assert_close(torch.load("mnist_net.pt", weights_only=True), model.state_dict())
    assert not stop_requested
    request_stop()
    assert stop_requested


@pytest.mark.parametrize("value", [1.0, float("nan")])
def test_only_a_nonfinite_loss_requests_a_pause(ctl, value):
    ctl.attach(Fake())
    initial_state = ctl.state
    loss = torch.tensor(value)

    # --8<-- [start:pause]
    if not torch.isfinite(loss):
        caliper.pause()
    # --8<-- [end:pause]

    assert ctl.state == (initial_state if value == 1.0 else _controls.RUN_PAUSING)
