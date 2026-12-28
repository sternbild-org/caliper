"""Check the example producer on the CPU and the Python sender without a viewer."""

import runpy
from pathlib import Path
from unittest.mock import patch

import torch

from caliper import _net
from caliper._env_gen import CALIPER_NETIO


def test_first_run_publishes_the_mean_square_of_the_displayed_weights():
    script = Path(__file__).resolve().parents[3] / "examples/python/first_run.py"
    run = runpy.run_path(str(script))["run"]
    with (
        patch("caliper.show", autospec=True) as show,
        patch("caliper.series", autospec=True) as series,
        patch("caliper.spin"),
        patch("torch.randn", return_value=torch.tensor([[1.0, -1.0]])),
        patch.dict(run.__globals__, range=lambda count: [0]),
        patch("time.sleep"),
    ):
        run()

    (weights,) = show.call_args.args
    show.assert_called_once_with(weights, name="weights")
    (loss,) = series.call_args.args
    series.assert_called_once_with(loss, name="loss")
    torch.testing.assert_close(loss, weights.square().mean())


def test_server_cell_returns_the_sender_for_the_next_cell(monkeypatch):
    monkeypatch.setenv(CALIPER_NETIO, "0")
    # --8<-- [start:server]
    import caliper

    server = caliper.serve()
    # --8<-- [end:server]
    try:
        assert server is _net.current_server()
        caliper.series(1.0, "loss")
    finally:
        caliper.close()
    assert server.closed
    assert server.stats()["series"] == {"loss": 1}
