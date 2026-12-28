"""Publish a heatmap and loss from one thread. Close the stream even on error.

>>> from contextlib import redirect_stdout
>>> from unittest.mock import MagicMock, patch
>>> import math
>>> sender, np = MagicMock(), MagicMock()
>>> sender.param.return_value.value = 2.0
>>> np.random.default_rng.return_value.standard_normal.return_value.astype.return_value = -3.0
>>> with patch.dict("sys.modules", numpy=np, caliper=sender, time=MagicMock()), patch.dict(run.__globals__, range=lambda count: [40]), redirect_stdout(None):
...     run()
>>> sender.show.assert_called_once_with(-6.0, "weights", cmap="rdbu")
>>> sender.series.assert_called_once_with(math.exp(-1.0) / 2, "loss")
"""


def run():
    # --8<-- [start:script]
    import math
    import time

    import numpy as np

    import caliper

    server = caliper.serve(port=0)
    print("viewer:", server.url, flush=True)
    print("stream:", server.stream_url, flush=True)

    gain = caliper.param("gain", 1.0, min=0.1, max=4.0)

    rng = np.random.default_rng(0)
    grid = rng.standard_normal((32, 32)).astype(np.float32)

    try:
        for step in range(200):
            caliper.step(step)
            scale = float(gain.value)
            caliper.show(grid * scale, "weights", cmap="rdbu")
            loss = math.exp(-step / 40.0) / scale
            caliper.series(loss, "loss")
            time.sleep(0.05)
    finally:
        caliper.close()
    # --8<-- [end:script]


if __name__ == "__main__":
    run()
