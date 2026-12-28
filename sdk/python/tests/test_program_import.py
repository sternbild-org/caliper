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
        # The test compares this ImportError with the error from the program installer.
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


def _fail_imports(monkeypatch, errors):
    # Exercise the import statements even when the native extensions are installed.
    for name in errors:
        monkeypatch.delattr(caliper, name.split(".")[1], raising=False)
        monkeypatch.delitem(sys.modules, name, raising=False)

    def find_spec(fullname, path, target=None):
        if fullname in errors:
            raise errors[fullname]
        return None

    monkeypatch.setattr(sys, "meta_path", [SimpleNamespace(find_spec=find_spec), *sys.meta_path])


def test_loaded_producer_reports_both_registry_errors(monkeypatch, without_producer):
    producer = SimpleNamespace(ABI_VERSION=_programs.PRODUCER_ABI, SHARES_CONTEXT=False,
                               prepare=lambda source, entry: None)
    monkeypatch.setattr(caliper, "_producer", producer, raising=False)
    errors = {"caliper._netio": ImportError("sender module missing"),
              "caliper._live": OSError("live library missing")}
    _fail_imports(monkeypatch, errors)

    error = _install(monkeypatch, SimpleNamespace(device="cuda:0"))
    assert error["code"] == PROGRAM_UNAVAILABLE
    for module, cause in errors.items():
        assert module in error["message"]
        assert str(cause) in error["message"]


def test_producer_load_oserror_refuses_the_program(monkeypatch, without_producer):
    _fail_imports(monkeypatch, {"caliper._producer": OSError("producer library missing")})
    monkeypatch.setitem(_programs._STATE, "rt", None)
    # No input needs the registry. The runtime must load the producer itself.
    item = _programs.install("probe", {"output": {"kind": "tensor", "shape": [1]}}, "")
    assert item["state"] == "refused"
    assert item["error"]["code"] == PROGRAM_UNAVAILABLE
    assert "caliper._producer" in item["error"]["message"]
    assert "producer library missing" in item["error"]["message"]
