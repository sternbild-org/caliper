"""Publish a heatmap and loss from one thread. Close the stream even on error."""

import math
import time


def sample(grid, step, gain):
    """Scale the grid and divide the loss by the same gain.

    After one decay interval, a gain of two doubles the weight and halves the loss.

    >>> weight, loss = sample(-3.0, 40, 2.0)
    >>> weight
    -6.0
    >>> loss == math.exp(-1.0) / 2
    True
    """
    return grid * gain, math.exp(-step / 40.0) / gain


def run(steps):
    import numpy as np

    import caliper

    server = caliper.serve(port=0)
    try:
        print("viewer:", server.url, flush=True)
        print("stream:", server.stream_url, flush=True)
        gain = caliper.param("gain", 1.0, min=0.1, max=4.0)
        rng = np.random.default_rng(0)
        grid = rng.standard_normal((32, 32)).astype(np.float32)

        for step in steps:
            caliper.step(step)
            weights, loss = sample(grid, step, float(gain.value))
            caliper.show(weights, "weights", cmap="rdbu")
            caliper.series(loss, "loss")
    finally:
        caliper.close()


def demo_steps():
    # Pace the demo to give the reader time to open the viewer.
    for step in range(200):
        yield step
        time.sleep(0.05)


if __name__ == "__main__":
    run(demo_steps())
