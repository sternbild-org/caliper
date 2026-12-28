"""Check the hub producer at the Caliper Py boundary without a live hub."""

import runpy
from pathlib import Path
from unittest.mock import DEFAULT, call, patch

import numpy as np

import caliper


def test_hub_producer_sends_the_diagonal_and_reciprocal_loss():
    script = Path(__file__).resolve().parents[3] / "examples/python/hub_streaming.py"
    run = runpy.run_path(str(script))["run"]
    with patch.multiple(caliper, autospec=True, connect=DEFAULT, step=DEFAULT, series=DEFAULT,
                        show=DEFAULT, close=DEFAULT) as sender, patch.dict(
        run.__globals__, range=lambda count: [0, 3]
    ), patch("time.sleep"):
        connection = run()

    sender["connect"].assert_called_once_with()
    assert connection is sender["connect"].return_value
    assert sender["step"].call_args_list == [call(0), call(3)]
    assert sender["series"].call_args_list == [call(1.0, "loss"), call(0.25, "loss")]
    first, last = sender["show"].call_args_list
    for view, scale in ((first, 1), (last, 4)):
        matrix, name = view.args
        assert name == "diag"
        np.testing.assert_array_equal(matrix, np.diag([scale] * 16))
    sender["close"].assert_called_once_with()
