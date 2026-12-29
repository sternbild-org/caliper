"""Optional trainer callbacks. Import the module for the trainer that owns the run."""

from numbers import Real

import caliper
from caliper._wire_frame import _name


def _log_scalars(metrics, step):
    for name, value in metrics.items():
        if not isinstance(value, Real) or isinstance(value, bool):
            continue
        try:
            caliper._name_ok(name)
            if "\0" in name or not _name(name):
                continue
        except ValueError:
            # An invalid view id cannot identify this metric. Never rename it to another metric.
            continue
        caliper.series(value if type(value) in (float, int) else float(value), name, step=step)
