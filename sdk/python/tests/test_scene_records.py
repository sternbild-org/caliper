"""Check which entity parts a recursive scene clear removes."""

from caliper._scene_records import Clear


def test_recursive_clear_preserves_static_parts_and_sibling_paths():
    clear = Clear("room", seq=1, stamp_ns=0, path="arm", recursive=True, static=False)

    assert clear.removes("arm/joint", static=False)
    assert not clear.removes("arm/joint", static=True)
    assert not clear.removes("armature/joint", static=False)
