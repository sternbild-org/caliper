"""Use the scheduling class of a foreground training process."""
import sys

if sys.platform == "darwin":
    from .priority_mac import foreground
else:
    from .priority_other import foreground
