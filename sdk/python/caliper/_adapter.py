"""The framework adapter: the only part of Caliper LIB that calls torch for the run itself.

The producer runtime and the managed run (``caliper._managed``) are written against this
interface, so that a later framework needs only a new adapter. The interface follows
``design/producer-runtime.md`` ("Framework Adapter Interface") and the "Framework Adapter" section
of the trajectory spec:

- ``export``: a tensor as a DLPack capsule, without a copy.
- ``framework_done`` and ``before_write``: the two sync points of the producer runtime.
- ``step_marks``: marks on the framework's queue that time the training steps without a wait, for
  the cadence of the producer runtime.
- ``hooks``: call back with module outputs, gradients and each optimizer step.
- ``probe``: run the model forward on inputs that Caliper supplies.
- ``state`` and ``restore``: save and load the model and the optimizer, for a fork.
- ``points`` and ``ablate``: the intervention points of the model and the ablation of one point
  through a forward hook (``design/gpu-programs.md``, Interventions), in ``caliper._ablate``.

Every function but ``probe`` is built, and ``probe`` raises ``NotImplementedError``. The loss tap of
``caliper.watch(model, optimizer)`` (the wrapper of ``torch.autograd.backward``) lives here because
it patches torch. The shipped torch reductions of the data views and the forward and gradient hooks of
``caliper._watch`` stay where they are.
"""
from __future__ import annotations

from . import _device

import atexit
import functools
import io
import threading
import time
import weakref
from collections import deque

__all__ = ["TorchAdapter", "TORCH", "StepMarks"]

_MODEL = "model"
_OPTIMIZER = "optimizer"
_ADAPTER_ONLY = "adapter_only"


def _is_adapter_model(model, optimizer) -> bool:
    """Return True when ``model`` trains PEFT or Diffusers adapters over frozen base weights."""
    if optimizer is None or not getattr(model, "peft_config", None):
        return False
    has_trainable = False
    has_frozen = False
    for _, param in model.named_parameters():
        if param.requires_grad:
            has_trainable = True
        else:
            has_frozen = True
        if has_trainable and has_frozen:
            break
    if not (has_trainable and has_frozen):
        return False
    named_buffers = getattr(model, "named_buffers", None)
    if named_buffers is not None and any(buf.requires_grad for _, buf in named_buffers()):
        return False
    return True


class TorchAdapter:
    """The torch adapter of the producer runtime and of the managed run.

    Attributes:
        loss (list): ``[count, tensor]``: how many 0-d tensors ``backward()`` ran on while the
            loss tap is on, and the last one, detached (``None`` before the first). The list is
            shared, so a reader keeps a reference to it and reads both items in one statement.
    """

    def __init__(self):
        self.loss: list = [0, None]
        self._tap_lock = threading.Lock()
        self._tap_users = 0
        self._tap_orig = None
        self._event = None                  # completion event for framework_done
        self._optimizers: list = []         # the optimizers that hooks() saw
        self._hooks: dict = {}              # id(model) -> the handles that hooks() made

    # -- The producer runtime ------------------------------------------------------
    def export(self, tensor):
        """Give ``tensor`` as a DLPack capsule, without a copy.

        For a buffer object, the capsule holds the allocation and its
        byte offset is the storage offset times the item size. A tensor that is not contiguous is
        refused.

        Args:
            tensor (torch.Tensor): The tensor that a blueprint binds.

        Returns:
            PyCapsule: The DLPack capsule of the tensor.

        Raises:
            ValueError: When the tensor is not contiguous.
            RuntimeError: When this torch cannot export the tensor's device through DLPack.
        """
        if not tensor.is_contiguous():
            raise ValueError("the tensor is not contiguous, and the producer runtime never copies a "
                             "tensor")
        try:
            return tensor.detach().__dlpack__()     # detach shares the storage; no copy
        except (BufferError, TypeError) as e:
            raise RuntimeError(f"this torch cannot export the tensor through DLPack: {e}") from e

    def framework_done(self) -> None:
        """Finish writes before a producer reads framework storage."""
        name = _device.preferred()
        if name == _device.HOST:
            return
        if _device.uses_buffer(name):
            if self._event is None:
                self._event = _device.backend(name).Event()
            self._event.record()
            self._event.synchronize()
        else:
            _device.backend(name).synchronize()

    def framework_fence(self):
        """Record a pollable fence after the framework's current work."""
        name = _device.preferred()
        if name == _device.HOST:
            return None
        event = _device.backend(name).Event()
        event.record()
        return event

    def step_marks(self):
        """Only the shared command queue needs a mark to submit each step."""
        name = _device.preferred()
        if _device.uses_buffer(name):
            return StepMarks(_device.backend(name).Event)
        return None

    def storage_device(self, device):
        """Resolve a PyTorch allocation request before a tensor exists."""
        import torch
        # An integer is the ordinal on the framework's stream backend.
        dev = torch.device(_device.STREAM, device) if isinstance(device, int) else torch.device(device)
        target = _device.of(dev)
        if not target.capabilities.registered_storage:
            raise ValueError(f"The device {dev} has no registered storage")
        return torch.device(dev.type, target.index)

    def allocator_pool(self, device, alloc, free):
        """Build a PyTorch memory pool over the producer's callbacks."""
        import torch
        # PyTorch exposes a private constructor for each allocator backend.
        allocator = getattr(torch._C, f"_{device.type}_customAllocator")(alloc, free)
        return _device.backend(device).MemPool(allocator)

    def save_rng(self, model_tensors, device):
        """Keep evaluation from changing the training generators."""
        import torch
        states = [(torch.random.set_rng_state, torch.random.get_rng_state())]
        # A model can span multiple ordinals. Save each backend's generators once.
        streams = {t.device.type for t in model_tensors if _device.tensor(t).capabilities.stream_ordered}
        for name in streams:
            module = _device.backend(name)
            states.append((module.set_rng_state_all, module.get_rng_state_all()))
        if _device.uses_buffer(device):
            module = _device.backend(device)
            try:
                states.append((module.set_rng_state, module.get_rng_state()))
            except (AttributeError, RuntimeError):
                pass  # some framework versions lack this generator
        return states

    def before_write(self, callback) -> None:
        """Call ``callback`` before torch writes a bound tensor again.

        For parameters this is a step pre-hook of the optimizer.

        Args:
            callback (Callable[[], None]): Called on the training thread.

        Raises:
            RuntimeError: When :meth:`hooks` has seen no optimizer yet.
        """
        if not self._optimizers:
            raise RuntimeError("before_write needs the optimizer that hooks() was given")
        for opt in self._optimizers:
            h = opt.register_step_pre_hook(lambda *_a, **_k: callback())
            self._hooks.setdefault(id(opt), []).append(h)

    def hooks(self, model, optimizer, on_outputs, on_grads, on_step) -> None:
        """Call back with the outputs and the gradients of modules, and at each optimizer step.

        Args:
            model (torch.nn.Module): The watched model.
            optimizer (torch.optim.Optimizer | None): Its optimizer, or ``None``.
            on_outputs (Callable): Called with a module's name and its output.
            on_grads (Callable): Called with a parameter's name and its gradient.
            on_step (Callable[[], None]): Called before each optimizer step.

        A callback that is ``None`` installs no hook, thus a caller pays only for what it uses.
        The module of ``model`` itself has the name ``""``. :meth:`unhook` removes the hooks.
        """
        made = self._hooks.setdefault(id(model), [])
        if on_outputs is not None:
            for name, mod in model.named_modules():
                made.append(mod.register_forward_hook(
                    lambda _m, _i, out, name=name: on_outputs(name, out)))
        if on_grads is not None:
            for name, p in model.named_parameters():
                if p.requires_grad:
                    made.append(p.register_post_accumulate_grad_hook(
                        lambda t, name=name: on_grads(name, t.grad)))
        if optimizer is not None:
            if all(o is not optimizer for o in self._optimizers):
                self._optimizers.append(optimizer)
            if on_step is not None:
                made.append(optimizer.register_step_pre_hook(lambda *_a, **_k: on_step()))

    def unhook(self, model) -> None:
        """Remove the hooks that :meth:`hooks` put on ``model``.

        Args:
            model (torch.nn.Module): The model that :meth:`hooks` was given.
        """
        for h in self._hooks.pop(id(model), []):
            h.remove()

    def probe(self, model, inputs):
        """Run ``model`` forward on ``inputs`` that Caliper supplies, without gradients.

        Args:
            model (torch.nn.Module): The watched model.
            inputs (PyCapsule): A DLPack capsule of the inputs, for example a grid.

        Returns:
            PyCapsule: The outputs as a DLPack capsule.

        Raises:
            NotImplementedError: Not available yet.
        """
        raise NotImplementedError("TorchAdapter.probe is not available")

    # -- interventions (design/gpu-programs.md, Interventions) ----------------------
    def points(self, model) -> list:
        """List the intervention points of ``model``.

        Each module of ``model.named_modules()`` is a point with its dotted name. A module with an
        integer ``num_heads``, ``n_heads`` or ``n_head`` and one child ``nn.Linear`` named
        ``out_proj``, ``o_proj``, ``c_proj`` or ``proj``, whose ``in_features`` divides by the head
        count, also gives the points ``<module>#<h>``, one for each head.

        Args:
            model (torch.nn.Module): The watched model.

        Returns:
            list[dict]: One item for each point, in the model's order, with the keys ``point``,
            ``kind`` (``"module"`` or ``"head"``), ``module``, ``head`` (an index or ``None``),
            ``type`` (the module's class name) and ``shape`` (``None`` until a forward pass).
            Supported decoders also expose residual, MLP, and attention pattern probes.
            Semantic points use kind ``"module"`` and add ``probe``, ``layer``, and ``pattern`` fields.
        """
        from ._ablate import points
        return points(model)

    def ablate(self, model, point: str):
        """Set the output of one point of ``model`` to zero, from its next forward pass.

        A module's point zeroes its output with a forward hook. A head's point zeroes that head's
        slice of the input of the module's output projection with a forward pre-hook. The caller
        installs it at a step boundary, between two optimizer steps.

        Args:
            model (torch.nn.Module): The watched model.
            point (str): A point that :meth:`points` lists.

        Returns:
            Callable[[], None]: Removes the ablation; calling it twice does nothing.

        Raises:
            KeyError: When ``model`` has no such point.
        """
        from ._ablate import ablate
        return ablate(model, point)

    # -- State of a fork -----------------------------------------------------
    def state(self, model, optimizer=None, extra=None) -> bytes:
        """Serialize the state of ``model`` and ``optimizer``, with ``extra`` fields, as bytes.

        The bytes are a ``torch.save`` file of one dict: ``model`` (the model's ``state_dict()``,
        or only trainable adapter weights when ``model`` trains adapters over frozen base weights
        with ``peft_config``), ``optimizer`` (the optimizer's ``state_dict()``, or ``None``), an
        optional ``adapter_only`` flag, and each item of ``extra``. Thus
        ``torch.load(path, weights_only=True)["model"]`` reads the saved weights.

        Args:
            model (torch.nn.Module): The model.
            optimizer (torch.optim.Optimizer | None): The optimizer, or ``None`` for an
                inference run.
            extra (dict | None): More fields of plain values (numbers, strings, lists, dicts).
                The keys ``model``, ``optimizer`` and ``adapter_only`` are refused.

        Returns:
            bytes: The serialized state.

        Raises:
            ValueError: When ``extra`` has the key ``model``, ``optimizer`` or ``adapter_only``.
        """
        import torch
        out = dict(extra or {})
        if _MODEL in out or _OPTIMIZER in out or _ADAPTER_ONLY in out:
            raise ValueError("extra must not have the keys 'model', 'optimizer' and 'adapter_only'")
        if _is_adapter_model(model, optimizer):
            trainable_keys = {name for name, p in model.named_parameters() if p.requires_grad}
            full_sd = model.state_dict()
            out[_MODEL] = {k: v for k, v in full_sd.items() if k in trainable_keys}
            out[_ADAPTER_ONLY] = True
        else:
            out[_MODEL] = model.state_dict()
        out[_OPTIMIZER] = None if optimizer is None else optimizer.state_dict()
        buf = io.BytesIO()
        torch.save(out, buf)
        return buf.getvalue()

    def restore(self, data: bytes, model, optimizer=None, *, check=None) -> dict:
        """Load the bytes of [`state`][caliper._adapter.TorchAdapter.state] into ``model`` and
        ``optimizer``, and return the extra fields.

        The file is read with ``weights_only=True`` onto the CPU. ``load_state_dict`` then copies
        the weights to the devices of the model's parameters, and the optimizer moves its state
        to them. An adapter-only state checks that the saved keys match the trainable parameters of
        ``model`` and loads only those keys. The optimizer state of a file without one leaves
        ``optimizer`` as it is.

        Args:
            data (bytes): The bytes of ``state``, for example the content of a checkpoint file.
            model (torch.nn.Module): The model, with the same parameter names and shapes.
            optimizer (torch.optim.Optimizer | None): The optimizer, or ``None``.
            check (Callable[[dict], None] | None): Gets the extra fields before any state loads.
                When it raises, the model and the optimizer stay as they are.

        Returns:
            dict: The extra fields that ``state`` was given.

        Raises:
            ValueError: When the data is not a dict with the key ``model``.
            RuntimeError: When the model does not match the state (from ``load_state_dict`` or an
                adapter parameter mismatch).
        """
        import torch
        got = torch.load(io.BytesIO(data), map_location=_device.HOST, weights_only=True)
        if not isinstance(got, dict) or _MODEL not in got:
            raise ValueError("the data is not a state of TorchAdapter.state")
        adapter_only = bool(got.pop(_ADAPTER_ONLY, False))
        model_state = got.pop(_MODEL)
        opt = got.pop(_OPTIMIZER, None)
        if check is not None:
            check(got)
        if adapter_only:
            trainable_keys = {name for name, p in model.named_parameters() if p.requires_grad}
            if not isinstance(model_state, dict) or set(model_state.keys()) != trainable_keys:
                raise RuntimeError("adapter checkpoint keys do not match trainable model parameters")
            incompatible = model.load_state_dict(model_state, strict=False)
            if incompatible.unexpected_keys:
                raise RuntimeError("adapter checkpoint contains unexpected keys: "
                                   + ", ".join(incompatible.unexpected_keys))
        else:
            model.load_state_dict(model_state)
        if optimizer is not None and opt is not None:
            optimizer.load_state_dict(opt)
        return got

    # -- the loss tap of watch(model, optimizer) -----------------------------------
    def tap_on(self) -> None:
        """Keep the last 0-d tensor that ``backward()`` runs on in ``loss``; counted per user.

        A wrapper of ``torch.autograd.backward`` (which ``Tensor.backward`` calls) does it. The
        first user puts the wrapper on.
        """
        import torch
        with self._tap_lock:
            self._tap_users += 1
            if self._tap_orig is not None:
                return
            orig = torch.autograd.backward
            Tensor = torch.Tensor
            loss = self.loss

            @functools.wraps(orig)
            def backward(tensors, *args, **kwargs):
                if type(tensors) is Tensor and tensors.ndim == 0:
                    loss[1] = tensors.detach()
                    loss[0] += 1
                return orig(tensors, *args, **kwargs)
            backward._caliper_loss_tap = True
            torch.autograd.backward = backward
            self._tap_orig = orig

    def tap_off(self) -> None:
        """End one user of the loss tap. The last user takes the wrapper off.

        A wrapper that another library put on top of ours stays, and ours below it keeps calling
        through.
        """
        import torch
        with self._tap_lock:
            self._tap_users -= 1
            if self._tap_users > 0 or self._tap_orig is None:
                return
            if getattr(torch.autograd.backward, "_caliper_loss_tap", False):
                torch.autograd.backward = self._tap_orig
            self._tap_orig = None
            self.loss[1] = None


class StepMarks:
    """Marks of the training steps on the framework's queue, read without a wait.

    :meth:`record` puts one mark after the work that the framework has queued so far. On a deferred queue this
    also gives that work to the GPU, because the framework holds its work until a sync point
    and the GPU would otherwise idle until then. :meth:`poll` returns each mark that completed since
    the last call as ``(step, lo, hi)``: the mark completed after ``lo`` and before ``hi`` on the
    caller's clock. The queue runs in order, thus a mark completes after every earlier mark.
    :meth:`wait` polls until the mark of one step completed; it is the first sync point of a pass.

    Args:
        event (Callable[[], object]): Makes one event with ``record()`` and ``query()``.
        size (int): The events in the ring. A mark whose event is needed again before it
            completed is dropped, and the caller gets no time for it.
    """

    SIZE = 256

    def __init__(self, event, size: int = SIZE):
        self._ring = [event() for _ in range(size)]
        self._next = 0
        self._pending: deque = deque()      # (step, event, time of the record), oldest first
        self._seen = float("-inf")          # the last poll that found the oldest mark pending
        _MARKS.add(self)

    def record(self, step: int, now: float) -> None:
        """Put the mark of ``step`` after the queued work; ``now`` is the caller's clock."""
        if len(self._pending) >= len(self._ring) - 1:
            self._pending.popleft()         # its event is recorded again below: no time for it
        ev = self._ring[self._next]
        self._next = (self._next + 1) % len(self._ring)
        ev.record()
        self._pending.append((step, ev, now))

    def poll(self, now: float) -> list:
        """Return ``(step, lo, hi)`` for each mark that completed since the last call."""
        out = []
        while self._pending:
            step, ev, at = self._pending[0]
            if not ev.query():
                self._seen = now
                break
            self._pending.popleft()
            out.append((step, max(at, self._seen), now))
        return out

    def wait(self, step: int, clock=time.perf_counter) -> list:
        """Poll until the mark of ``step`` and every earlier mark completed, and return what
        :meth:`poll` returned on the way. It spins for the first 0.5 ms, then naps 20 µs."""
        out = []
        start = clock()
        while True:
            now = clock()
            out += self.poll(now)
            if not self._pending or self._pending[0][0] > step:
                return out
            time.sleep(0 if now - start < 5e-4 else 2e-5)

    def pending(self) -> int:
        """The marks that did not complete yet."""
        return len(self._pending)

    def clear(self) -> None:
        """Forget the marks that did not complete yet; their times are never returned."""
        self._pending.clear()


_MARKS: weakref.WeakSet[StepMarks] = weakref.WeakSet()
TORCH = TorchAdapter()
"""The torch adapter of this process."""


@atexit.register
def _clear_events() -> None:
    """Release events before module teardown clears torch._C."""
    TORCH._event = None
    for marks in list(_MARKS):
        marks._pending.clear()
        marks._ring.clear()
