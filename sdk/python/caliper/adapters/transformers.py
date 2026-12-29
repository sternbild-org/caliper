"""Callbacks for the Hugging Face Trainer."""

from transformers import TrainerCallback

import caliper
from . import _log_scalars


class CaliperCallback(TrainerCallback):
    """Forward each completed update and each scalar in the log of the main process."""

    def on_step_end(self, args, state, control, **kwargs):
        if state.is_world_process_zero:
            caliper.step(state.global_step)

    def on_log(self, args, state, control, logs=None, **kwargs):
        if state.is_world_process_zero and logs:
            _log_scalars(logs, state.global_step)
