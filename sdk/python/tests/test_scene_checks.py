"""Check the wire size of scene labels in UTF-8."""

import pytest

from caliper import _wire
from caliper._scene_checks import _check_labels


def test_label_limit_counts_utf8_bytes():
    # The wire name field permits NAME_MAX bytes. Each accented letter takes two.
    label = "é" * (_wire.NAME_MAX // 2) + "a" * (_wire.NAME_MAX % 2)
    assert _check_labels(label, 1) == [label]
    with pytest.raises(ValueError):
        _check_labels(label + "a", 1)
