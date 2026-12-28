"""Check the order of the checkpoint and the next step of the active run."""

from test_controls import ctl  # noqa: F401

import caliper


def test_step_uses_the_package_checkpoint_before_it_advances_the_run(ctl, monkeypatch):
    seen = []
    checkpoint = caliper._before_step

    def observe(step):
        seen.append((ctl.n, step))
        checkpoint(step)

    monkeypatch.setattr(caliper, "_before_step", observe)
    current = ctl.n
    caliper.step(current + 1)
    assert seen == [(current, current + 1)]
    assert ctl.n == current + 1
