"""Check calls on a scene after another scene takes its name."""

import pytest

import caliper


def test_old_scene_cannot_clear_its_replacement(monkeypatch):
    monkeypatch.setattr(caliper._ROUTES, "auto_routes", lambda: ())
    old = caliper.scene("room")
    caliper.remove(old.name)
    current = caliper.scene(old.name)
    try:
        with pytest.raises(ValueError, match="was removed and made again"):
            old.clear(recursive=True, static=True)
        assert current.clear(recursive=True, static=True)
    finally:
        caliper.remove(current.name)
