"""Shared storage, queue order and ownership across the Caliper Py DLPack boundary."""

from contextlib import closing

import pytest
import test_programs
import torch

from caliper import _device, _programs, _ring, live
from caliper._adapter import TORCH
from conftest import requires_cuda, requires_mps

native_device = test_programs.native_device
native_run = test_programs.native_run


class Provider:
    """The DLPack protocol from PyTorch 2.15, torch/_tensor.py lines 1550 and 1699."""

    def __init__(self, tensor):
        self.tensor = tensor

    def __dlpack_device__(self):
        return self.tensor.__dlpack_device__()

    def __dlpack__(self, **kwargs):
        return self.tensor.__dlpack__(**kwargs)


@pytest.fixture(params=[
    ("cpu", "torch"), ("cpu", "protocol"),
    pytest.param(("mps", "torch"), marks=(pytest.mark.gpu, requires_mps)),
    pytest.param(("mps", "mlx.core"), marks=(pytest.mark.gpu, requires_mps)),
    pytest.param(("cuda", "torch"), marks=(pytest.mark.gpu, requires_cuda)),
    pytest.param(("cuda", "cupy"), marks=(pytest.mark.gpu, requires_cuda)),
], ids=lambda pair: "-".join(pair))
def exchange(request):
    device, library = request.param
    return device, _consumer(library)


def _consumer(library):
    if library == "protocol":
        return Provider
    consumer = pytest.importorskip(library, reason=f"{library} is needed for this DLPack exchange",
                                   exc_type=ModuleNotFoundError)
    return lambda tensor: consumer.from_dlpack(tensor, copy=False)


def _alias(source, consume, *, as_torch=True):
    if not _device.tensor(source).host:
        TORCH.framework_done()
    peer = consume(source)
    assert _device.tensor(peer) == _device.tensor(source)
    alias = torch.from_dlpack(peer, copy=False)
    assert alias.device == source.device
    assert alias.shape == source.shape and alias.stride() == source.stride()
    assert alias.dtype == source.dtype and alias.data_ptr() == source.data_ptr()
    if _device.uses_buffer(source.device):
        assert alias.storage_offset() == source.storage_offset()
    # The protocol provider only exports a tensor. Real consumers can read their own array.
    return alias if as_torch or isinstance(peer, Provider) else peer


def test_adapter_keeps_the_offset_and_storage_after_export(exchange):
    device, consume = exchange
    # A Metal program requires a multiple of 256 bytes at the start of the input.
    source = torch.zeros(64 + 16, device=device)[64:].view(4, 4)
    alias = _alias(source, consume)
    result = torch.from_dlpack(TORCH.export(alias))
    assert result.data_ptr() == source.data_ptr()
    assert result[1, 2].item() == 0
    source[1, 2] = 37
    if not _device.tensor(source).host:
        TORCH.framework_done()
    assert result[1, 2].item() == 37
    del source, alias
    assert result[1, 2].item() == 37


def test_adapter_refuses_a_transpose_from_each_provider(exchange):
    device, consume = exchange
    source = torch.arange(12, device=device, dtype=torch.float32).view(3, 4).T
    alias = _alias(source, consume)
    with pytest.raises(ValueError) as refusal:
        TORCH.export(alias)
    assert str(refusal.value) == "the tensor is not contiguous, and the producer runtime never copies a tensor"


def test_consumer_retains_a_live_slot_after_close(exchange):
    device, consume = exchange
    if device == "cuda" and not _device.supports_slots(torch.device(device)):
        pytest.skip("CUDA live slots require pageable memory access through host page tables")
    spec = _ring.ViewSpec(_ring.KIND_HEATMAP, (2, 3), torch.float32, torch.device(device))
    with live.SessionTransport.open(session_file=False) as session:
        slot = session.alloc("values", spec, 1, "payload", spec.shape, spec.dtype)
        info = session.segment("values").info()
        offset = info["slot_offsets"][1]
        if _device.uses_buffer(slot.device):
            assert slot.untyped_storage().data_ptr() == info["mtl_buffer"]
            assert slot.storage_offset() * slot.element_size() == offset
        else:
            assert slot.data_ptr() == info["host_ptr"] + offset
        slot.zero_()
        result = _alias(slot, consume, as_torch=False)
        assert result[1, 2].item() == 0
        slot[1, 2] = 11
        if not _device.tensor(slot).host:
            TORCH.framework_done()
        assert result[1, 2].item() == 11
        session.remove("values")
        del slot
    assert result[1, 2].item() == 11


def test_program_reports_the_refusal_before_it_binds_a_transpose(native_run):
    model, _ = native_run
    model.payload = model.payload.view(4, 4).T
    result = _programs.install("copy_values", test_programs.COPY_DECL, test_programs.COPY_TENSOR)
    assert result["state"] == "refused"
    assert result["error"]["code"] == "program.import_refused"
    assert result["error"]["message"] == "The tensor is not contiguous, and the producer never copies an input."


@pytest.mark.parametrize("provider", ["torch", "read-only", "external"])
def test_program_reads_the_last_write_after_the_source_goes_away(native_device, provider):
    source = torch.zeros(64 + 16, device=native_device)[64:]
    with closing(_programs._producer_module().Runtime()) as runtime:
        if provider == "external":
            library = "mlx.core" if _device.uses_buffer(native_device) else "cupy"
            capsule = TORCH.export(_alias(source, _consumer(library)))
        elif provider == "read-only":
            capsule = source.__dlpack__(max_version=(1, 0), read_only=True)
        else:
            capsule = TORCH.export(source)
        handle = runtime.bind("payload", capsule)
        program = runtime.program("copy_values", test_programs.COPY_TENSOR, [("payload", handle)], "tensor",
                                  tensor_shape=[source.numel()])
        source.fill_(37)
        TORCH.framework_done()
        del capsule, source
        assert runtime.run([program], 0, 0.0, 1)["ran"] == 1
        result = torch.from_dlpack(runtime.output(program, "out")[0])
        assert runtime.stats()["imports_in_place"] == 1
        assert runtime.stats()["bytes_copied"] == 0
    assert torch.equal(result.cpu(), torch.full((16,), 37.0))
