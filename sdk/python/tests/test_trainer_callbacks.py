"""Events from Lightning 2.5.5 and Transformers 4.57.1 with no trainer installation."""
from importlib import import_module
import sys
from types import ModuleType, SimpleNamespace

import pytest

import caliper


@pytest.fixture
def calls(monkeypatch):
    events = []

    def series(value, name="series", rate=None, *, items=None, step=None):
        assert rate is None and items is None
        events.append((name, value, step))

    monkeypatch.setattr(caliper, "series", series)
    monkeypatch.setattr(caliper, "step", lambda n: events.append(("step", n)))
    return events


@pytest.fixture
def trainers(monkeypatch):
    # Use distinct bases so that the callback and logger contracts stay separate.
    for name in ("lightning", "lightning.pytorch", "lightning.pytorch.loggers", "transformers"):
        monkeypatch.setitem(sys.modules, name, ModuleType(name))
    sys.modules["lightning.pytorch"].Callback = type("Callback", (), {})
    sys.modules["lightning.pytorch.loggers"].Logger = type("Logger", (), {"save": lambda self: None})
    sys.modules["transformers"].TrainerCallback = type("TrainerCallback", (), {})
    package = import_module("caliper.adapters")
    for name in ("lightning", "transformers"):
        monkeypatch.delitem(sys.modules, f"caliper.adapters.{name}", raising=False)
        monkeypatch.delattr(package, name, raising=False)
    yield
    for name in ("lightning", "transformers"):
        sys.modules.pop(f"caliper.adapters.{name}", None)
        if hasattr(package, name):
            delattr(package, name)


def test_lightning_logs_only_the_metrics_for_this_update(trainers, calls):
    from caliper.adapters.lightning import CaliperCallback

    callback = CaliperCallback()
    model = SimpleNamespace(automatic_optimization=True)
    trainer = SimpleNamespace(is_global_zero=True, loggers=[], global_step=5,
                              fit_loop=SimpleNamespace(_should_accumulate=lambda: accumulating))
    # trainer/trainer.py:991,1020 brackets fit. The checkpoint starts at five updates.
    callback.on_fit_start(trainer, model)
    # loops/training_epoch_loop.py:367,376 calls the batch hook before the logger.
    # trainer/connectors/logger_connector/logger_connector.py:159-166,112-120
    # omits intermediate batches and supplies its own log step, including after resume.
    for batch, (accumulating, update, log_step) in enumerate([
        (True, 5, None), (False, 6, 5), (True, 6, None), (False, 7, None), (False, 8, 7),
    ]):
        trainer.global_step = update
        callback.on_train_batch_end(trainer, model, {"loss": 100}, None, batch)
        if log_step is not None:
            metrics = {"train/loss": 2.5} if log_step == 5 else {"lr": 0.01}
            for logger in trainer.loggers:
                logger.log_metrics(metrics, step=log_step)
                logger.save()
    callback.on_fit_end(trainer, model)
    assert trainer.loggers == []
    assert calls == [("step", 6), ("train/loss", 2.5, 5), ("step", 7), ("step", 8), ("lr", 0.01, 7)]


def test_trainer_logs_at_the_restored_global_step(trainers, calls):
    from caliper.adapters.transformers import CaliperCallback

    callback = CaliperCallback()
    state = SimpleNamespace(global_step=12, is_world_process_zero=True)
    # transformers/trainer.py:2767 emits only on_substep_end for accumulation.
    # Lines 2753-2755 advance global_step before on_step_end. Line 3793 dispatches on_log.
    for n in (13, 14, 15):
        state.global_step = n
        callback.on_step_end(None, state, None)
        if n == 14:
            logs = {"loss": 2.3, "learning_rate": 0.01, "epoch": 1, "details": [3]}
            callback.on_log(None, state, None, logs)
            assert logs["details"] == [3]
    callback.on_log(None, state, None, {"eval_loss": 1.2})
    assert calls == [("step", 13), ("step", 14), ("loss", 2.3, 14), ("learning_rate", 0.01, 14),
                     ("epoch", 1, 14), ("step", 15), ("eval_loss", 1.2, 15)]


def test_only_the_main_process_forwards_events(trainers, calls):
    from caliper.adapters.lightning import CaliperCallback as Lightning
    from caliper.adapters.transformers import CaliperCallback as Trainer

    trainer = SimpleNamespace(is_global_zero=False, loggers=[])
    lightning = Lightning()
    lightning.on_fit_start(trainer, None)
    lightning.on_train_batch_end(trainer, None, None, None, 0)
    lightning.on_fit_end(trainer, None)
    assert trainer.loggers == []
    state = SimpleNamespace(is_world_process_zero=False)
    Trainer().on_step_end(None, state, None)
    Trainer().on_log(None, state, None, {"loss": 2})
    assert calls == []


def test_invalid_view_names_and_non_numeric_entries_are_omitted(trainers, calls):
    from caliper.adapters.transformers import CaliperCallback

    state = SimpleNamespace(is_world_process_zero=True, global_step=0)
    logs = {"": 1, "a##b": 2, "a\0b": 3, "é" * 32: 4, "note": "text", "flag": True, "ok": 0}
    CaliperCallback().on_log(None, state, None, logs)
    assert calls == [("ok", 0, 0)]


@pytest.mark.parametrize("package", ["lightning", "transformers"])
def test_missing_trainer_raises_the_normal_import_error(monkeypatch, package):
    monkeypatch.setitem(sys.modules, package, None)
    with pytest.raises(ModuleNotFoundError, match=package):
        import_module(f"caliper.adapters.{package}")
