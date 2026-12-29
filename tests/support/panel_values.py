"""The numbers that Caliper MCP gives in base64."""
from __future__ import annotations

import base64

import numpy as np


def decode_values(values: dict) -> np.ndarray:
    dtype = {"f32": "<f4", "f64": "<f8"}[values["dtype"]]
    return np.frombuffer(base64.b64decode(values["base64"]), dtype=dtype)
