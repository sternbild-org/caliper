"""Check how the producer retains a batch when a clear precedes publication."""

from caliper import _wire
from caliper._scene_records import Batch, Clear
from caliper._scene_state import SceneState


def test_static_snapshot_restores_its_part_after_a_clear():
    state = SceneState("room", "3d", "+y", "m", None)
    key = ("arm", _wire.PART_POINTS)
    with state.lock:
        state.admit(*key)
        clear = Clear(state.name, state.next_seq(), 0, "arm", recursive=False, static=True)
        state.apply_clear(clear)
        assert key not in state.batches

    batch = Batch(state.name, *key, seq=0, stamp_ns=0, static=True, params={}, tensors={}, stats=None)
    with state.lock:
        state.retain_batch(batch)
        assert state.static[key] is batch
        assert key in state.batches
        assert state.kinds["arm"] == {_wire.PART_POINTS}
