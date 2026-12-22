"""Device selection at the DLPack boundary."""
import pytest
import torch

from caliper import _device
from caliper._devices_gen import DLPACK_DEVICE_KINDS, DeviceKind


@pytest.mark.parametrize("code,kind", DLPACK_DEVICE_KINDS.items())
def test_protocol_selects_registered_kind_without_export(code, kind):
    class Provider:
        def __dlpack_device__(self):
            # A non-default ordinal detects loss of the device index.
            return code, 1

    assert _device.tensor(Provider()) == (kind, 1)


def test_unregistered_type_cannot_claim_host_memory():
    class Unknown:
        def __dlpack_device__(self):
            return max(DLPACK_DEVICE_KINDS) + 1, 0

    assert _device.tensor(Unknown()).kind is None


def test_native_capabilities_match_tensor_ordinal():
    from caliper import _netio

    value = torch.empty((), device=_device.preferred())
    code, index = value.__dlpack_device__()
    query = _netio._device_capabilities(int(DLPACK_DEVICE_KINDS[code]), index)
    assert _device.tensor(value).capabilities._asdict() == query


def test_host_tensor_uses_host_kind():
    assert _device.tensor(torch.empty((), device="cpu")).kind == DeviceKind.CPU
