"""Publish one series and one heatmap to a hub. Close the sender on any exit.

At step three the diagonal grows fourfold and the loss falls to a quarter.

>>> sample(3)
(0.25, 4)
"""

# --8<-- [start:script]
import time


def sample(step):
    scale = step + 1
    return 1.0 / scale, scale


def run(steps):
    import numpy as np

    # --8<-- [start:connection]
    import caliper

    hub = caliper.connect()
    # --8<-- [end:connection]
    try:
        for step in steps:
            caliper.step(step)
            loss, scale = sample(step)
            caliper.series(loss, "loss")
            caliper.show(np.eye(16, dtype=np.float32) * scale, "diag")
    finally:
        caliper.close()
    return hub


def demo_steps():
    # Leave time for the viewer to attach and see the diagonal change.
    for step in range(100):
        yield step
        time.sleep(0.05)


if __name__ == "__main__":
    run(demo_steps())
# --8<-- [end:script]
