"""Program refusals for an absent native runtime and for host storage."""

import sys
from types import SimpleNamespace

import pytest
import torch

import caliper
from caliper import _device, _programs
from caliper._codes_gen import PROGRAM_IMPORT_REFUSED, PROGRAM_UNAVAILABLE


@pytest.fixture
def without_producer(monkeypatch):
    monkeypatch.setitem(_programs._STATE, "mod", None)
    monkeypatch.delattr(caliper, "_producer", raising=False)
    monkeypatch.setitem(sys.modules, "caliper._producer", None)
    # Discard probe results from a different set of native modules.
    _device._capabilities.cache_clear()
    yield
    _programs.remove("probe")
    _device._capabilities.cache_clear()


def _install(monkeypatch, tensor):
    model = SimpleNamespace(named_parameters=lambda: [("images", tensor)])
    monkeypatch.setitem(_programs._STATE, "model", model)
    declaration = {"inputs": [{"var": "images", "source": "live:images"}],
                   "output": {"kind": "tensor", "shape": [1]}}
    item = _programs.install("probe", declaration, "")
    assert item["state"] == "refused"
    return item["error"]


def test_missing_native_modules_report_the_producer_import_error(monkeypatch, without_producer):
    for module in ("_netio", "_live"):
        monkeypatch.delattr(caliper, module, raising=False)
        monkeypatch.setitem(sys.modules, f"caliper.{module}", None)
    with pytest.raises(ImportError) as missing:
        from caliper import _producer  # noqa: F401

    # Only the device metadata is needed. No accelerator allocation takes place.
    error = _install(monkeypatch, SimpleNamespace(device="cuda:0"))
    assert error["code"] == PROGRAM_UNAVAILABLE
    assert "caliper._producer" in error["message"]
    assert str(missing.value) in error["message"]


def test_host_tensor_keeps_the_storage_refusal(monkeypatch, without_producer):
    error = _install(monkeypatch, torch.zeros(1, device="cpu"))
    assert error["code"] == PROGRAM_IMPORT_REFUSED
    assert error["message"] == "The tensor images is on cpu. The producer needs importable device storage."
