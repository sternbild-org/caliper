"""Public series coordinates at the local snapshot and retained history boundaries."""
import pytest
import torch

import caliper
from caliper import _net
from caliper._net_ring import NetRing


class Viewer:
    def attached(self):
        return True

    def alloc(self, name, spec, slot, role, shape, dtype):
        return torch.empty(shape, dtype=dtype)

    def publish(self, name, slot, meta):
        self.steps = meta.series_steps
        self.values = slot.payload[:meta.series_total].tolist()

    def remove(self, name):
        pass


@pytest.fixture
def viewer():
    target = Viewer()
    route = caliper._attach_transport(target, rate=0)
    yield target
    caliper._detach_transport(route)


def test_explicit_steps_leave_gaps_without_extra_samples(viewer):
    caliper.series(1, "sparse", step=0)
    caliper.series(torch.tensor(2.0), "sparse", step=17)
    caliper.series(torch.tensor([[3]]), "sparse", step=2**63 - 1)
    assert viewer.steps == (0, 17, 2**63 - 1)
    assert viewer.values == [1, 2, 3]


def test_resume_removes_the_tail_and_repeated_step_replaces_its_value(viewer):
    for i, step in enumerate((2, 8, 12, 5, 5)):
        caliper.series(i, "resume", step=step)
    assert viewer.steps == (2, 5)
    assert viewer.values == [0, 4]


def test_index_series_keeps_every_value(viewer):
    caliper.series(torch.tensor([3, 4]), "by_index")
    caliper.series(5, "by_index")
    assert viewer.steps is None
    assert viewer.values == [3, 4, 5]


@pytest.mark.parametrize("first,second", [(None, 0), (0, None)])
def test_first_call_fixes_the_axis_even_after_removal(viewer, first, second):
    name = f"axis_{first}"
    caliper.series(1, name, step=first)
    caliper.remove(name)
    with pytest.raises(ValueError, match=name):
        caliper.series(2, name, step=second)


@pytest.mark.parametrize("step", [-1, 2**63, 1.0, True, torch.tensor(1)])
def test_step_requires_a_nonnegative_host_integer_in_the_wire_field(step, viewer):
    with pytest.raises(ValueError, match="step"):
        caliper.series(1, "invalid_step", step=step)


def test_rejected_batch_does_not_choose_an_axis(viewer):
    with pytest.raises(ValueError, match="one"):
        caliper.series(torch.ones(2), "batch", step=1)
    caliper.series(2, "batch")
    assert viewer.values == [2]


def test_wrap_and_rewind_never_restore_evicted_samples(viewer):
    for i in range(caliper.SERIES_CAPACITY + 1):
        caliper.series(i, "wrap_by_step", step=i, rate=1)
    caliper.series(-1, "wrap_by_step", step=2)
    assert viewer.steps == (1, 2)
    assert viewer.values == [1, -1]


def test_late_viewer_gets_only_the_revised_samples(viewer, monkeypatch):
    ring = NetRing()
    producer = _net._Producer(ring, {}, None)
    monkeypatch.setattr(caliper, "_series_tap", ring.tap)
    for i, step in enumerate((1, 6, 8, 4, 4)):
        caliper.series(i, "late_steps", step=step)
    state = ring.series["late_steps"]
    producer._pump_series(state)
    history = producer.history(state)
    assert history.values(history.first(), history.total).tolist() == [0, 4]
    assert history.stamps_slice(history.first(), history.total)[:, 0].tolist() == [1, 4]
