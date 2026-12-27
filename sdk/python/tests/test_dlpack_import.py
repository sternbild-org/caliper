"""The native view consumes the capsule and releases its owner even on refusal."""

import weakref

import numpy as np
import pytest

import caliper

pytestmark = [pytest.mark.gpu, pytest.mark.usefixtures("offscreen256")]


@pytest.mark.parametrize("versioned", [False, True])
@pytest.mark.parametrize("dtype", [np.float32, np.float64])
def test_view_consumes_capsule_once(versioned, dtype):
    tensor = np.zeros((2, 3), dtype=dtype)
    owner = weakref.ref(tensor)
    capsule = tensor.__dlpack__(max_version=(1, 0)) if versioned else tensor.__dlpack__()
    del tensor
    assert owner() is not None

    submit = caliper._native_core().view_tensor
    if dtype == np.float64:
        with pytest.raises(ValueError, match="unsupported dtype"):
            submit("capsule", capsule)
    else:
        submit("capsule", capsule)
    assert owner() is None
    with pytest.raises(ValueError, match="unconsumed DLPack capsule"):
        submit("capsule", capsule)
