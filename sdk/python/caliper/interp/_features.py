"""Expose dictionary weights and apply live edits on the model thread.

The backend owns each hook group. Hooks report failures through their callbacks.
"""
from __future__ import annotations

import re
from typing import TYPE_CHECKING

import torch

from .._codes_gen import INTERVENE_BAD_REQUEST
from .._intervention_protocol import InterventionError
from .._autorelease_mac import autorelease_scope
from .._machine_budget import CleanStop

if TYPE_CHECKING:
    from ._backend import Backend

# Local examples require no external service. Callers opt in to a remote lookup.
DEFAULT_ALLOW_ONLINE = False
_MISSING_DICTIONARY_LAYER = "dictionary has no layer {layer}"


def window_bounds(position: int, length: int, width: int) -> tuple[int, int]:
    """Center the Neuronpedia window on the feature without crossing a document boundary."""
    start = position - width // 2
    return max(0, start), min(length, start + width)


def feature_window(rank, document, position, activation, begin, width, ids, tokens, *,
                   values=None, truncated=False, from_text=False):
    """Align a live or saved example. The disk index computes activations on demand."""
    center = width // 2
    left = center - (position - begin)

    def padded(items):
        slots = [None] * width
        slots[left:left + len(items)] = items
        return slots

    # A text example can contain a valid token with no single vocabulary ID.
    id_slots, token_slots = padded(ids), padded(tokens)
    source = token_slots if from_text else id_slots
    row = {
        "example_id": rank,
        "document_id": document,
        "position": position,
        "activation": activation,
        "window_start": begin,
        "center": center,
        "token_ids": id_slots,
        "tokens": token_slots,
        "positions": padded(range(begin, begin + len(tokens))),
        "valid": [item is not None for item in source],
    }
    if values is not None:
        row["activations"] = padded([float(value) for value in values])
    row["document_truncated"] = truncated
    return row


class _LayerWeightsShim:
    """Expose per-layer dimensions and lazy decoder slice lookup."""

    def __init__(self, owner: "DictionaryView", layer: int):
        self._owner = owner
        self._layer = layer

    @property
    def W_enc(self):
        return self._owner.encoder_matrix(self._layer)

    @property
    def W_dec(self):
        return self._owner.decoder_proxy(self._layer)


class _DecoderRowProxy:
    """Slice decoder rows via ``_get_decoder_vectors`` without loading full lazy matrices."""

    def __init__(self, owner: "DictionaryView", layer: int):
        self._owner = owner
        self._layer = layer

    @property
    def shape(self) -> tuple[int, int]:
        meta = self._owner.metadata
        return (int(meta["latents"]), int(meta["width"]))

    @property
    def device(self) -> torch.device:
        return self._owner.device

    def __getitem__(self, idx):
        return self._owner.decoder_vectors(self._layer, idx)


class DictionaryView:
    """Uniform metadata and encode/decode view over ``TranscoderSet`` and ``SAE``."""

    def __init__(self, raw, *, kind: str, n_model_layers: int, dictionary_id: str, device: torch.device):
        self.raw = raw
        self.kind = kind
        self.device = torch.device(device)
        if kind == "transcoder":
            covered = sorted(int(k) for k in raw.transcoders.keys()) if isinstance(raw.transcoders, dict) else list(range(len(raw.transcoders)))
            first = raw[covered[0]]
            latents = int(first.d_transcoder)
            width = int(first.d_model)
            read_points = [f"layers.{l}.mlp_in" for l in covered]
            write_points = [f"layers.{l}.mlp_out" for l in covered]
            neuronpedia_id = None
            scan_name = getattr(raw, "scan_name", None) or dictionary_id
        elif kind == "sae":
            sae_map = raw if isinstance(raw, dict) else {self._infer_sae_layer(raw): raw}
            self.raw = sae_map
            covered = sorted(sae_map.keys())
            first = sae_map[covered[0]]
            latents = int(first.cfg.d_sae)
            width = int(first.cfg.d_in)
            read_points = [str(sae_map[l].cfg.metadata.hook_name or f"blocks.{l}.hook_resid_pre") for l in covered]
            write_points = [str(sae_map[l].cfg.metadata.hook_name_out or sae_map[l].cfg.metadata.hook_name or f"blocks.{l}.hook_resid_pre") for l in covered]
            neuronpedia_id = getattr(first.cfg.metadata, "neuronpedia_id", None)
            scan_name = dictionary_id
        else:
            raise ValueError(f"unsupported dictionary kind {kind!r}")

        self.covered_layers = tuple(covered)
        self.layers = [_LayerWeightsShim(self, l) if l in covered else None for l in range(n_model_layers)]
        self.metadata = {
            "dictionary_id": str(dictionary_id),
            "scan_name": str(scan_name),
            "kind": kind,
            "layers": int(n_model_layers),
            "covered_layers": list(covered),
            "latents": latents,
            "width": width,
            "read_points": read_points,
            "write_points": write_points,
            "neuronpedia_id": neuronpedia_id,
        }

    @staticmethod
    def _infer_sae_layer(sae) -> int:
        hook = str(getattr(sae.cfg.metadata, "hook_name", "") or "")
        m = re.search(r"(?:blocks|layers)\.(\d+)\.", hook)
        return int(m.group(1)) if m else 0

    def check_feature(self, layer: int, feature: int) -> None:
        if type(layer) is not int or layer not in self.covered_layers:
            raise InterventionError(_MISSING_DICTIONARY_LAYER.format(layer=layer), INTERVENE_BAD_REQUEST)
        latents = self.metadata["latents"]
        if type(feature) is not int or not 0 <= feature < latents:
            raise InterventionError(f"feature {feature} must be in 0..{latents - 1}", INTERVENE_BAD_REQUEST)

    def encoder_matrix(self, layer: int) -> torch.Tensor:
        if self.kind == "transcoder":
            return self.raw[layer].W_enc
        return self.raw[layer].W_enc

    def decoder_proxy(self, layer: int) -> _DecoderRowProxy:
        return _DecoderRowProxy(self, layer)

    def decoder_vectors(self, layer: int, feat_ids) -> torch.Tensor:
        if self.kind == "transcoder":
            single = isinstance(feat_ids, int)
            idx = torch.tensor([feat_ids], dtype=torch.long) if single else feat_ids
            vecs = self.raw[layer]._get_decoder_vectors(idx)
            return vecs[0] if single else vecs
        sae = self.raw[layer]
        return sae.W_dec[feat_ids]

    def encode(self, layer: int, x: torch.Tensor) -> torch.Tensor:
        if self.kind == "transcoder":
            return self.raw.encode_layer(x, layer)
        return self.raw[layer].encode(x)

    def parameters(self):
        if self.kind == "transcoder":
            return self.raw.parameters()
        params = []
        for sae in self.raw.values():
            params.extend(sae.parameters())
        return iter(params)

    def state_dict(self):
        if self.kind == "transcoder":
            return self.raw.state_dict()
        out = {}
        for l, sae in self.raw.items():
            for k, v in sae.state_dict().items():
                out[f"layer_{l}.{k}"] = v
        return out


class _FeatureLayerGroup:
    """Ordered live feature hooks on one layer with last-edit-wins at shared coordinates."""

    def __init__(self, backend: "Backend", executor, layer: int, target_module):
        self.backend = backend
        self.executor = executor
        self.layer = layer
        self.target_module = target_module
        self.members: list[_FeatureHook] = []
        self._cached_input: torch.Tensor | None = None
        self.handles: list = []
        self._install()

    def _install(self) -> None:
        model = self.backend.model
        mods = dict(model.named_modules())
        if self.backend.dictionary.kind == "transcoder":
            in_hook = f"blocks.{self.layer}.{self.backend.dictionary.raw.feature_input_hook}"
            out_hook = f"blocks.{self.layer}.{self.backend.dictionary.raw.feature_output_hook}"
            in_mod = mods[in_hook]
            out_mod = mods[out_hook]
            self.handles.append(in_mod.register_forward_hook(self._capture_input))
            self.handles.append(out_mod.register_forward_hook(self._apply_transcoder))
        else:
            sae = self.backend.dictionary.raw[self.layer]
            in_hook = str(sae.cfg.metadata.hook_name or f"blocks.{self.layer}.hook_resid_pre")
            out_hook = str(sae.cfg.metadata.hook_name_out or in_hook)
            if in_hook == out_hook:
                self.handles.append(mods[in_hook].register_forward_hook(self._apply_sae_same_point))
            else:
                self.handles.append(mods[in_hook].register_forward_hook(self._capture_input))
                self.handles.append(mods[out_hook].register_forward_hook(self._apply_sae_split_point))

    def close_if_empty(self) -> None:
        if self.members:
            return
        while self.handles:
            self.handles.pop().remove()
        self._cached_input = None
        self.executor._feature_groups.pop(self.layer, None)

    def _active_members(self, is_muted) -> list["_FeatureHook"]:
        active = [m for m in self.members if not m.removed and not is_muted(m)]
        active.sort(key=lambda m: self.executor.execution_order(m))
        return active

    def _capture_input(self, module, args, output):
        self._cached_input = output
        return None

    def _select_rows(self, tensor: torch.Tensor, selected_rows_fn) -> list[int]:
        chosen = selected_rows_fn(self.executor.model)
        batch = list(range(tensor.shape[0])) if chosen is None else list(chosen)
        if any(r >= tensor.shape[0] for r in batch):
            raise InterventionError("selected batch row is outside the live tensor")
        return batch

    def _apply_edits(self, acts: torch.Tensor, batch: list[int], active: list["_FeatureHook"]) -> tuple[torch.Tensor, set[int]]:
        acts_mod = acts.clone()
        touched_features: set[int] = set()
        seq_len = acts.shape[1]
        for member in active:
            member.calls += 1
            spec = member.spec
            positions = spec.get("positions", list(range(seq_len)))
            if any(p >= seq_len for p in positions):
                member.fail(InterventionError("selected position is outside the live tensor"))
                continue
            if not positions:
                continue
            feat = int(spec["feature"])
            touched_features.add(feat)
            b_idx = torch.tensor(batch, device=acts.device, dtype=torch.long)[:, None]
            p_idx = torch.tensor(positions, device=acts.device, dtype=torch.long)[None, :]
            if spec["op"] == "clamp":
                acts_mod[b_idx, p_idx, feat] = float(spec["value"])
            elif spec["op"] == "scale":
                # Scale relative to current activation in the chain so ordered edits compose,
                # while clamp overwrites (last-edit-wins at shared coordinates).
                acts_mod[b_idx, p_idx, feat] = acts_mod[b_idx, p_idx, feat] * float(spec["multiplier"])
        return acts_mod, touched_features

    def _apply_transcoder(self, module, args, output):
        x_in = self._cached_input
        self._cached_input = None
        if x_in is None:
            return None
        active = self._active_members(self.members[0].is_muted) if self.members else []
        if not active:
            return None
        try:
            batch = self._select_rows(output, active[0].selected_rows)
            if not batch:
                return None
            with torch.no_grad(), autorelease_scope(output.device):
                acts = self.backend.dictionary.encode(self.layer, x_in)
                acts_mod, touched = self._apply_edits(acts, batch, active)
                if not touched:
                    return None
                feat_list = sorted(touched)
                feat_t = torch.tensor(feat_list, device=acts.device, dtype=torch.long)
                deltas = (acts_mod.index_select(-1, feat_t) - acts.index_select(-1, feat_t)).to(output.dtype)
                if not torch.any(deltas != 0):
                    return output
                dec_vecs = self.backend.dictionary.decoder_vectors(self.layer, feat_t).to(
                    device=output.device, dtype=output.dtype
                )
                mlp_delta = deltas @ dec_vecs
                if not torch.isfinite(mlp_delta).all().item():
                    raise InterventionError("feature intervention produced a nonfinite tensor")
                return output + mlp_delta
        except CleanStop:
            raise
        except Exception as exc:
            for m in list(active):
                m.fail(exc)
            return None

    def _apply_sae_same_point(self, module, args, output):
        return self._run_sae(output, output)

    def _apply_sae_split_point(self, module, args, output):
        x_in = self._cached_input
        self._cached_input = None
        if x_in is None:
            return None
        return self._run_sae(x_in, output)

    def _run_sae(self, x_in: torch.Tensor, output: torch.Tensor):
        active = self._active_members(self.members[0].is_muted) if self.members else []
        if not active:
            return None
        try:
            batch = self._select_rows(output, active[0].selected_rows)
            if not batch:
                return None
            sae = self.backend.dictionary.raw[self.layer]
            with torch.no_grad(), autorelease_scope(output.device):
                acts = sae.encode(x_in)
                acts_mod, touched = self._apply_edits(acts, batch, active)
                if not touched or torch.equal(acts_mod, acts):
                    return output
                base_dec = sae.decode(acts).to(output.dtype)
                mod_dec = sae.decode(acts_mod).to(output.dtype)
                res = output + (mod_dec - base_dec)
                if not torch.isfinite(res).all().item():
                    raise InterventionError("SAE intervention produced a nonfinite tensor")
                return res
        except CleanStop:
            raise
        except Exception as exc:
            for m in list(active):
                m.fail(exc)
            return None


class _FeatureHook:
    """Removable handle for one ``clamp`` or ``scale`` specification."""

    def __init__(self, group: _FeatureLayerGroup, spec: dict, on_error, is_muted, selected_rows):
        self.group = group
        self.spec = spec
        self.on_error = on_error
        self.is_muted = is_muted
        self.selected_rows = selected_rows
        self.calls = 0
        self.errors = 0
        self.error: str | None = None
        self.removed = False

    def __call__(self) -> None:
        if self.removed:
            return
        self.removed = True
        self.on_error = None
        if self in self.group.members:
            self.group.members.remove(self)
        self.group.close_if_empty()

    def fail(self, exc: BaseException) -> None:
        self.errors += 1
        self.error = f"{type(exc).__name__}: {exc}"[:300]
        cb = self.on_error
        self()
        if cb is not None:
            try:
                cb(self.error)
            except CleanStop:
                raise
            except Exception:
                pass
