"""Each DLPack alias retains the allocation after the native owner goes away."""

import pytest
import torch


@pytest.mark.gpu
def test_host_aliases_share_storage_after_buffer_release(native_window):
    from caliper import _native

    values = torch.tensor([3.0, 5.0])
    buffer = _native.SharedBuffer(values.nbytes)
    first = torch.from_dlpack(buffer.dlpack("cpu", "float32", values.shape))
    capsule = buffer.dlpack("cpu", "float32", values.shape)
    assert first.data_ptr() == buffer.address
    first.copy_(values)
    del first, buffer
    assert torch.equal(torch.from_dlpack(capsule), values)
