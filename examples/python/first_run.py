"""Publish the weights and their mean square from the training thread."""

import time


def update(weights, noise):
    """Decay the old weights and add a sample of noise.

    >>> update(1.0, 0.0)
    0.98
    >>> update(0.0, 1.0)
    0.05
    """
    return 0.98 * weights + 0.05 * noise


def run(weights, steps):
    import torch

    import caliper

    for step in steps:
        weights = update(weights, torch.randn_like(weights))
        loss = weights.pow(2).mean()
        caliper.show(weights, name="weights")
        caliper.series(loss.detach(), name="loss")


def demo_steps():
    # Pace the updates while the reader attaches a viewer.
    for step in range(200):
        yield step
        time.sleep(0.05)


if __name__ == "__main__":
    import torch

    import caliper

    device = "mps" if torch.backends.mps.is_available() else ("cuda" if torch.cuda.is_available() else "cpu")
    run(torch.randn(32, 32, device=device), demo_steps())
    caliper.spin(3.0)
