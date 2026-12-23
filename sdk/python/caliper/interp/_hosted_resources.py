"""Resource loading and fixture setup for hosted inference."""
from __future__ import annotations

from .. import _device

from inspect import Parameter, signature
import os
from pathlib import Path

import torch

from .._autorelease_mac import autorelease_scope
from .._env_gen import CALIPER_AGENT_OFFLINE, CALIPER_FEATURE_INDEX
from ._backend import load_backend
from ._index import FeatureIndex, LiveFeatureIndex, build_index
from ._memory import MemoryGuard

DEFAULT_PROMPT = "He saw a carrot and had to grab it, his hunger was like a starving"
READ_ONLY_PARAMS = frozenset({
    "output.baseline",
    "output.steered",
    "output.status",
    "output.progress",
    "clamp.status",
})
ALL_PANELS = ("graph", "output", "examples")


def _accepts_kwarg(fn, name: str) -> bool:
    parameters = signature(fn).parameters
    return any(p.kind == Parameter.VAR_KEYWORD for p in parameters.values()) or (
        name in parameters
        and parameters[name].kind in (Parameter.POSITIONAL_OR_KEYWORD, Parameter.KEYWORD_ONLY)
    )


class _FixtureDisplay:
    """Copy host fixture tensors to the selected display device on request."""

    TENSORS = (
        "trace.counts", "trace.node_i", "trace.node_f", "trace.edge_i", "trace.edge_f",
        "trace.label_text", "trace.probs", "trace.logit_tokens", "trace.logit_label_text",
        "examples.tokens", "examples.activations", "examples.example_ids",
        "examples.valid_tokens", "examples.label_text",
        "output.probs", "output.tokens", "output.label_text",
        "patch.grid",
    )

    def __init__(self, guard: MemoryGuard, *, device=_device.BUFFER):
        self.guard = guard
        self.device = torch.device(device)
        if _device.working_set(self.device) and self.device.index is None:
            self.device = torch.device(self.device.type, _device.of(self.device).index)

    def publish(self) -> int:
        from .. import _programs
        from . import _publish

        with _publish._publication_scope():
            with _programs._LOCK:
                values = {n: _publish._TENSORS[n] for n in self.TENSORS if n in _publish._TENSORS}
            pending = [(n, t) for n, t in values.items() if _device.tensor(t).host]
            if not pending:
                return 0
            with autorelease_scope(self.device):
                self.guard.check("fixture display copy start")
                converted = {n: t.detach().contiguous().to(device=self.device, copy=True) for n, t in pending}
                self.guard.check("fixture display copy complete")
            _publish._publish_many(converted)
            return sum(t.numel() * t.element_size() for _, t in pending)


def fixture_resources(directory: str | Path) -> Path:
    """Materialize deterministic ``tiny-lm`` transcoders and an example index on disk."""
    root = Path(directory)
    root.mkdir(parents=True, exist_ok=True)
    backend = load_backend("tiny-lm")
    backend.dictionary.raw.to_safetensors(str(root))
    if not (root / "index").exists():
        docs = [
            ("doc-0", backend.tokenize("ABCD")[0].tolist()),
            ("doc-1", backend.tokenize("EFGH")[0].tolist()),
            ("doc-2", backend.tokenize("ABEF")[0].tolist()),
        ]
        build_index(
            root,
            docs,
            model=backend.model,
            tokenizer=backend.tokenizer,
            dictionary=backend.dictionary,
            provenance={"partition": "tiny-lm-fixture"},
            context_length=16,
        )
    return root


def load_resources(model_name: str, dictionary_path: str | Path, *, device=None, memory_limit_gb: float | None = None, progress=None):
    """Load ``(backend, index, guard)`` for hosted inference."""
    is_tiny = str(model_name) == "tiny-lm"
    if device is None:
        dev = torch.device(_device.HOST) if is_tiny else None
    else:
        dev = torch.device(device)
    guard = None
    if not is_tiny:
        from ._backend import default_device
        actual_dev = dev if dev is not None else default_device()
        guard = MemoryGuard(memory_limit_gb, actual_dev)
        guard.check("hosted load start")

    backend = load_backend(model_name, dictionary_path, device=dev, guard=guard, progress=progress)
    if callable(progress):
        progress(stage="index", label="Loading example index (stage 3/3)", done=None, total=None)
    env_index = os.environ.get(CALIPER_FEATURE_INDEX, "").strip()
    resolved_index = Path(env_index).expanduser() if env_index else FeatureIndex.resolve(dictionary_path)
    if resolved_index is not None:
        index = FeatureIndex(
            resolved_index,
            model=backend.model,
            tokenizer=backend.tokenizer,
            dictionary=backend.dictionary,
            memory=guard,
        )
    else:
        index = LiveFeatureIndex(backend, memory=guard, allow_online=os.environ.get(CALIPER_AGENT_OFFLINE) != "1")
    if callable(progress):
        progress(stage="index", label="Model resources ready (3/3)", done=3, total=3)
    return backend, index, guard
