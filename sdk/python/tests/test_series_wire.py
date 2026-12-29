"""Explicit SERIES coordinates and the unmodified index form."""
from pathlib import Path

import numpy as np
import pytest

from caliper import _wire as w

FIXTURES = Path(__file__).resolve().parents[3] / "tests/support/fixtures/wire_v3"
MAX_STEP = 2**63 - 1


def test_series_axes_round_trip():
    for name, cut, steps in (("series_steps/rewind", 5, [9, 17]),
                             ("series_steps/maximum", MAX_STEP, [MAX_STEP]),
                             ("v3_2/series_stamps", None, None), ("series", None, None)):
        data = (FIXTURES / f"{name}.bin").read_bytes()
        msg = w.decode(data)
        assert msg.replace_from == cut
        if steps is None:
            assert msg.steps is None
        else:
            assert msg.steps.array().tolist() == steps
        assert w.encode(msg, minor=w.decode_frame(data).minor) == data


@pytest.mark.parametrize("steps", [[9], [-1, 9], [9, 9], [17, 9]])
def test_invalid_steps(steps):
    f = w.decode_frame((FIXTURES / "series_steps/rewind.bin").read_bytes())
    f.meta.pop("sections")
    f.meta["replace_from"] = 0
    f.sections[1] = w.Section.from_array("steps", np.asarray(steps, dtype=np.int64))
    with pytest.raises(w.MessageError) as error:
        w.decode(w.encode_frame(f.type, f.meta, f.sections))
    assert error.value.code == w.ERR_BAD_REQUEST
