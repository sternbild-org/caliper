"""Check which entity parts a recursive scene clear removes."""

from copy import deepcopy

from caliper._scene_records import Batch, Clear, Transform


def test_recursive_clear_preserves_static_parts_and_sibling_paths():
    clear = Clear("room", seq=1, stamp_ns=0, path="arm", recursive=True, static=False)

    assert clear.removes("arm/joint", static=False)
    assert not clear.removes("arm/joint", static=True)
    assert not clear.removes("armature/joint", static=False)


def _batch(arrays=None):
    return Batch("world", "camera", "image", 0, 1, False,
                 {"form": "encoded", "format": "png", "opacity": 0.5}, {}, None, arrays=arrays)


def _snapshot(record):
    return {name: (value, deepcopy(value)) for name, value in vars(record).items()}


def _check_unchanged(record, before, *changed):
    after = vars(record)
    assert after.keys() == before.keys()
    for name in before.keys() - set(changed):
        original, value = before[name]
        assert after[name] is original
        assert after[name] == value


def test_batch_keeps_arrays_from_the_constructor():
    arrays = {"pixels": b"image"}
    original = _batch()
    before = _snapshot(original)
    fields = vars(original).copy()
    del fields["arrays"]
    batch = Batch(**fields, arrays=arrays)
    assert batch.arrays is arrays
    _check_unchanged(batch, before, "arrays")


def test_publish_sets_the_step_sequence_and_pass_flag():
    batch = _batch()
    before = _snapshot(batch)
    batch.publish(3, 7, True)
    assert batch.step == 3
    assert batch.seq == 7
    assert batch.by_pass is True
    _check_unchanged(batch, before, "step", "seq", "by_pass")


def test_refuse_marks_the_batch_as_refused():
    batch = _batch()
    before = _snapshot(batch)
    batch.refuse()
    assert batch.refused is True
    _check_unchanged(batch, before, "refused")


def test_complete_keeps_the_params_dict_and_sets_optional_stats_and_arrays():
    arrays = {"pixels": b"image"}
    stats = [1.0, 2.0]
    batch = _batch()
    before = _snapshot(batch)
    batch.complete(arrays, stats)
    assert batch.params is before["params"][0]
    assert batch.params == {**before["params"][1], "stats": stats}
    assert batch.params["stats"] is stats
    assert batch.arrays is arrays
    _check_unchanged(batch, before, "params", "arrays")

    batch = _batch()
    before = _snapshot(batch)
    batch.complete(arrays)
    assert batch.arrays is arrays
    _check_unchanged(batch, before, "arrays")


def test_replace_image_preserves_the_original_dicts():
    batch = _batch(arrays={"pixels": b"encoded", "extra": b"old"})
    before = _snapshot(batch)
    pixels = b"decoded"
    batch.replace_image(pixels, "color")
    assert batch.arrays == {"pixels": pixels}
    assert batch.arrays["pixels"] is pixels
    assert batch.params == {"form": "color", "opacity": 0.5}
    for name in ("arrays", "params"):
        original, value = before[name]
        assert vars(batch)[name] is not original
        assert original == value
    _check_unchanged(batch, before, "arrays", "params")


def test_keep_packed_retains_the_resources():
    batch = _batch()
    before = _snapshot(batch)
    packed = (["pixels"], [])
    batch.keep_packed(packed)
    assert batch.packed is packed
    _check_unchanged(batch, before, "packed")


def test_complete_retains_the_transform_values():
    transform = Transform("world", "camera", 1, 2, True, list(range(16)))
    before = _snapshot(transform)
    values = transform.matrix.copy()
    transform.complete(values)
    assert transform.values is values
    _check_unchanged(transform, before, "values")
