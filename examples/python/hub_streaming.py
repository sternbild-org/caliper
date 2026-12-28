"""Publish one series and one heatmap to a hub. Close the sender on any exit.

>>> from unittest.mock import MagicMock, patch
>>> sender, np = MagicMock(), MagicMock()
>>> np.eye.return_value = 1.0
>>> with patch.dict("sys.modules", numpy=np, caliper=sender, time=MagicMock()), patch.dict(run.__globals__, range=lambda count: [3]):
...     hub = run()
>>> sender.series.assert_called_once_with(0.25, "loss")
>>> sender.show.assert_called_once_with(4.0, "diag")
"""


def run():
    # --8<-- [start:script]
    import time

    import numpy as np

    import caliper

    hub = caliper.connect()
    for step in range(100):
        caliper.step(step)
        caliper.series(1.0 / (step + 1), "loss")
        caliper.show(np.eye(16, dtype=np.float32) * (step + 1), "diag")
        time.sleep(0.05)
    caliper.close()
    # --8<-- [end:script]
    return hub


if __name__ == "__main__":
    run()
