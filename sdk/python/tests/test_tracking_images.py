"""Image and artifact calls on runs that the training script owns."""

import sys
from importlib import import_module
from io import BytesIO
from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest
from PIL import Image

import caliper
import caliper.adapters


@pytest.fixture
def tracker(monkeypatch):
    def install(name, **hooks):
        monkeypatch.setitem(sys.modules, name, SimpleNamespace(**hooks))
        module = f"caliper.adapters.{name}"
        monkeypatch.delitem(sys.modules, module, raising=False)
        monkeypatch.delattr(caliper.adapters, name, raising=False)
        return import_module(module)

    yield install
    sys.modules.pop("caliper.adapters.mlflow", None)
    if hasattr(caliper.adapters, "mlflow"):
        del caliper.adapters.mlflow


def test_mlflow_logs_the_named_view_at_the_run_step(monkeypatch, tracker):
    pixels = np.array([[[12, 45, 67, 255]]], dtype=np.uint8)
    monkeypatch.setattr(caliper, "live_view_readback", {"fc1.weight": pixels}.__getitem__)
    images = []

    # MLflow 3.19.0, mlflow/tracking/client.py:3173.
    def record_image(run_id, image, *, key, step):
        images.append((run_id, key, step, image.tobytes()))

    tracker("mlflow", MlflowClient=lambda: SimpleNamespace(log_image=record_image))
    run = SimpleNamespace(info=SimpleNamespace(run_id="current"))

    # --8<-- [start:mlflow]
    from caliper.adapters.mlflow import log_image

    log_image(run, "fc1.weight", step=40)
    # --8<-- [end:mlflow]
    assert images == [("current", "fc1.weight", 40, pixels.tobytes())]


def test_mlflow_keeps_the_original_png_and_labels_the_artifact(tracker):
    artifacts = []

    # MLflow 3.19.0, mlflow/tracking/client.py:2846.
    def log_artifact(run_id, local_path, artifact_path=None):
        file = Path(local_path)
        artifacts.append((run_id, artifact_path, file.name, file.read_bytes()))

    adapter = tracker("mlflow", MlflowClient=lambda: SimpleNamespace(log_artifact=log_artifact))
    run = SimpleNamespace(info=SimpleNamespace(run_id="current"))
    data = BytesIO()
    Image.new("RGB", (1, 1)).save(data, "PNG", compress_level=0)
    adapter.log_image(run, "Class Separation", step=0, png=data.getvalue())
    assert artifacts == [("current", "caliper", "Class Separation - step 0.png", data.getvalue())]


def test_mlflow_requires_the_optional_package(monkeypatch):
    monkeypatch.setitem(sys.modules, "mlflow", None)
    with pytest.raises(ModuleNotFoundError) as error:
        import_module("caliper.adapters.mlflow")
    assert error.value.name == "mlflow"
