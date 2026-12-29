"""Publish the weights and their mean square from the training thread.

>>> from unittest.mock import MagicMock, patch
>>> sender, torch = MagicMock(), MagicMock()
>>> with patch.dict("sys.modules", torch=torch, caliper=sender, time=MagicMock()), patch.dict(run.__globals__, range=lambda count: [0]):
...     run()
>>> weights = sender.show.call_args.args[0]
>>> sender.series.assert_called_once_with(weights.pow(2).mean().detach(), name="loss")
"""


def run():
    # --8<-- [start:script]
    import time

    import torch

    import caliper

    device = "mps" if torch.backends.mps.is_available() else ("cuda" if torch.cuda.is_available() else "cpu")
    weights = torch.randn(32, 32, device=device)

    for step in range(200):
        weights = 0.98 * weights + 0.05 * torch.randn_like(weights)
        loss = weights.pow(2).mean()
        caliper.show(weights, name="weights")
        caliper.series(loss.detach(), name="loss")
        time.sleep(0.05)

    caliper.spin(3.0)
    # --8<-- [end:script]


if __name__ == "__main__":
    run()
