"""Lightning callbacks for automatic optimization."""

from lightning.pytorch import Callback
from lightning.pytorch.loggers import Logger

import caliper
from . import _log_scalars


class CaliperCallback(Callback, Logger):
    """Forward optimizer steps and the metrics that Lightning sends to its loggers."""

    name = "caliper"
    version = None

    def on_fit_start(self, trainer, pl_module):
        # Lightning sends the current log event only to loggers. Its metric cache also has older entries.
        if trainer.is_global_zero and self not in trainer.loggers:
            trainer.loggers.append(self)

    def on_fit_end(self, trainer, pl_module):
        if self in trainer.loggers:
            trainer.loggers.remove(self)

    def on_train_batch_end(self, trainer, pl_module, outputs, batch, batch_idx):
        if trainer.is_global_zero and not trainer.fit_loop._should_accumulate():
            caliper.step(trainer.global_step)

    def log_metrics(self, metrics, step=None):
        if step is not None:
            _log_scalars(metrics, step)

    def log_hyperparams(self, params, *args, **kwargs):
        """Hyperparameters are not metric samples."""
