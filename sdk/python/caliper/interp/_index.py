"""Bounded feature examples and promoted-token labels over Backend and disk indexes."""
from __future__ import annotations

from collections import Counter, OrderedDict
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import weakref

import numpy as np
import torch

from .._memory_pressure import register_warning_handler
from ._labels import token_label
from ._memory import CleanStop, MemoryGuard, autorelease_scope as _device_scope

from ._index_build import (
    INDEX_VERSION, MAX_TOKENS, TOP_EXAMPLES, _DOCUMENT, _TopTable, _encode_batch_layers,
    _positive_integer, _stable_topk, _tokenizer_hash, build_index,
)

WINDOW_TOKENS = 33
CACHE_FEATURES = 256
LABEL_FEATURES = 512
LABEL_VOCAB_CHUNK = 4096


def _output_embedding_weight(model) -> torch.Tensor:
    if hasattr(model, "W_U"):
        # TransformerLens W_U has shape (d_model, d_vocab); transpose to (d_vocab, d_model).
        return model.W_U.T
    get_out = getattr(model, "get_output_embeddings", None)
    if callable(get_out):
        return get_out().weight
    return model.lm_head.weight


class _PromotedLabelsMixin:
    """Shared chunked ``W_dec @ W_U`` promoted-token scoring and bounded LRU label cache."""

    def _token(self, token_id: int) -> str:
        return token_label(self.tokenizer, token_id)

    def _feature_key(self, layer, feature) -> tuple[int, int]:
        n_layers = int(self.dictionary.metadata["layers"])
        n_latents = int(self.dictionary.metadata["latents"])
        if type(layer) is not int or not 0 <= layer < n_layers:
            raise ValueError("feature layer outside dictionary")
        if type(feature) is not int or not 0 <= feature < n_latents:
            raise ValueError("feature index outside dictionary")
        if hasattr(self.dictionary, "covered_layers") and layer not in self.dictionary.covered_layers:
            raise ValueError(f"dictionary has no layer {layer}")
        return layer, feature

    def _check_open(self) -> None:
        if self.closed:
            raise ValueError("feature index is closed")
        if getattr(self.model, "training", False):
            raise ValueError("feature index requires a model in eval mode")

    def _promoted_many(self, features: list[tuple[int, int]], *, chunk_size: int = LABEL_VOCAB_CHUNK, check=None):
        output = _output_embedding_weight(self.model)
        best = np.empty((len(features), 0))
        ids = np.empty((len(features), 0), dtype=np.int64)
        with _device_scope(output.device), torch.inference_mode():
            directions = torch.stack([
                self.dictionary.layers[layer].W_dec[feature].to(device=output.device, dtype=output.dtype)
                for layer, feature in features
            ])
            for start in range(0, output.shape[0], chunk_size):
                if check is not None:
                    check("feature label chunk")
                with _device_scope(output.device):
                    chunk = output[start:start + chunk_size]
                    values = ((chunk @ directions[0]).unsqueeze(0) if len(features) == 1
                              else (chunk @ directions.T).T)
                    positions = torch.arange(start, start + values.shape[1], device=output.device)
                    values, positions = _stable_topk(values, positions, k=3)
                best, ids = _stable_topk(
                    torch.from_numpy(np.concatenate((best, values), axis=1)),
                    torch.from_numpy(np.concatenate((ids, positions), axis=1)),
                    k=3,
                )
        return [
            [{"token_id": int(i), "token": self._token(int(i)), "score": float(v)}
             for i, v in zip(row_ids, row_values)]
            for row_ids, row_values in zip(ids, best)
        ]


def _index_latents(metadata: dict):
    """Return the latent count from ``index.json`` using ``latents`` or ``features``."""
    latents = metadata.get("latents")
    features = metadata.get("features")
    if latents is not None and features is not None and latents != features:
        raise ValueError("index metadata has conflicting latents and features counts")
    return latents if latents is not None else features


def resolve_index_dir(path: str | os.PathLike | None) -> Path | None:
    """Resolve an on-disk ``FeatureIndex`` folder from an index or dictionary path.

    Checks ``path`` itself, ``path / "index"``, and (when ``path`` exists on disk)
    the sibling ``path.parent / "index"``. Returns the first directory containing
    ``index.json``, or ``None`` if no index is found.
    """
    if path is None or not isinstance(path, (str, os.PathLike)):
        return None
    raw = os.fspath(path)
    if not raw:
        return None
    root = Path(raw).expanduser()
    if (root / "index.json").is_file():
        return root
    nested = root / "index"
    if (nested / "index.json").is_file():
        return nested
    if root.exists():
        abs_root = Path(os.path.abspath(root))
        parent = abs_root.parent
        if parent != abs_root:
            sibling = parent / "index"
            if (sibling / "index.json").is_file():
                return sibling
    return None


def _register_index_pressure_handler(instance):
    ref = weakref.ref(instance)
    holder: list = []

    def _on_warning() -> None:
        obj = ref()
        if obj is None:
            if holder:
                holder[0]()
            return
        obj.clear_cache()

    unregister = register_warning_handler(_on_warning)
    holder.append(unregister)
    weakref.finalize(instance, unregister)
    return unregister


class FeatureIndex(_PromotedLabelsMixin):
    """Memory-mapped on-disk feature example table and promoted-token summaries."""

    @staticmethod
    def resolve(path: str | os.PathLike | None) -> Path | None:
        """Resolve an index folder from an index path or dictionary folder."""
        return resolve_index_dir(path)

    def __init__(self, dictionary_path, *, model, tokenizer, dictionary, memory=None):
        self.root = Path(dictionary_path)
        self.model = model
        self.tokenizer = tokenizer
        self.dictionary = dictionary
        dev = next(model.parameters()).device
        self.memory = memory if memory is not None else MemoryGuard(device=dev)
        self.closed = False
        self._cache: OrderedDict = OrderedDict()
        self._summaries: OrderedDict = OrderedDict()
        self._pressure_unregister = None

        idx_dir = resolve_index_dir(self.root)
        if idx_dir is None:
            raise FileNotFoundError(f"feature index not found for {self.root}")
        self.index_dir = idx_dir
        self.metadata = json.loads((idx_dir / "index.json").read_text(encoding="utf-8"))
        index_layers = self.metadata.get("layers")
        index_latents = _index_latents(self.metadata)
        if index_layers != dictionary.metadata["layers"] or index_latents != dictionary.metadata["latents"]:
            raise ValueError("index dimensions differ from dictionary")
        try:
            self.table = np.lib.format.open_memmap(idx_dir / "table.npy", mode="r")
            self.counts = np.lib.format.open_memmap(idx_dir / "counts.npy", mode="r")
            if self.table.shape[:2] != (index_layers, index_latents) or self.counts.shape != (index_layers, index_latents):
                raise ValueError("index table dimensions differ from dictionary")
            tok_bytes = (idx_dir / "tokens.bin").stat().st_size
            self.tokens = (np.memmap(idx_dir / "tokens.bin", mode="r", dtype="<u4", shape=(tok_bytes // 4,))
                           if tok_bytes else np.empty((0,), dtype="<u4"))
            doc_bytes = (idx_dir / "documents.bin").stat().st_size
            self.documents = (np.memmap(idx_dir / "documents.bin", mode="r", dtype=_DOCUMENT,
                                        shape=(doc_bytes // _DOCUMENT.itemsize,))
                              if doc_bytes else np.empty((0,), dtype=_DOCUMENT))
            self._label_identity = ("caliper.feature-labels.v1", self.metadata["index_hash"])
            self._pressure_unregister = _register_index_pressure_handler(self)
        except BaseException:
            self.close()
            raise

    @property
    def label_identity(self):
        self._check_open()
        return self._label_identity

    def clear_cache(self) -> None:
        self._cache.clear()
        self._summaries.clear()

    def close(self) -> None:
        self.closed = True
        unregister = getattr(self, "_pressure_unregister", None)
        self._pressure_unregister = None
        if unregister is not None:
            unregister()
        self.clear_cache()
        for name in ("table", "counts", "tokens", "documents"):
            val = getattr(self, name, None)
            setattr(self, name, None)
            mmap_obj = getattr(val, "_mmap", None)
            if mmap_obj is not None:
                mmap_obj.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _window_bounds(self, offset: int):
        doc_row = int(np.searchsorted(self.documents["start"], offset, side="right") - 1)
        if doc_row < 0 or offset >= len(self.tokens):
            raise ValueError("index example offset outside token store")
        doc = self.documents[doc_row]
        position = offset - int(doc["start"])
        begin, end = max(0, position - 16), min(int(doc["length"]), position + 17)
        return doc, position, begin, end

    def _windows(self, layer: int, feature: int) -> list[dict]:
        rows = []
        for rank, item in enumerate(self.table[layer, feature]):
            if item["activation"] <= 0:
                break
            offset = int(item["offset"])
            doc, position, begin, end = self._window_bounds(offset)
            left = 16 - (position - begin)
            ids = self.tokens[int(doc["start"]) + begin:int(doc["start"]) + end].astype(np.int64).tolist()
            slots = [None] * WINDOW_TOKENS
            slots[left:left + len(ids)] = ids
            positions = [None] * WINDOW_TOKENS
            positions[left:left + len(ids)] = list(range(begin, end))
            rows.append({
                "example_id": rank,
                "document_id": bytes(doc["id"]).decode("utf-8"),
                "position": position,
                "activation": float(item["activation"]),
                "window_start": begin,
                "center": 16,
                "token_ids": slots,
                "tokens": [self._token(i) if i is not None else None for i in slots],
                "positions": positions,
                "valid": [i is not None for i in slots],
                "document_truncated": bool(doc["truncated"]),
            })
        return rows

    def _summary(self, layer: int, feature: int, promoted: list[dict]) -> dict:
        frequency: Counter = Counter()
        for item in self.table[layer, feature]:
            if item["activation"] <= 0:
                break
            doc, _, begin, end = self._window_bounds(int(item["offset"]))
            start = int(doc["start"])
            frequency.update(self.tokens[start + begin:start + end].tolist())
        common = [
            {"token_id": int(i), "token": self._token(int(i)), "count": count}
            for i, count in sorted(frequency.items(), key=lambda item: (-item[1], item[0]))[:3]
        ]
        label = "Output: " + " | ".join(t["token"] for t in promoted)
        label += " / Examples: " + (" | ".join(t["token"] for t in common) or "none")
        return {
            "layer": layer,
            "feature": feature,
            "label": label,
            "count": int(self.counts[layer, feature]),
            "maximum": float(self.table[layer, feature, 0]["activation"]),
            "promoted_tokens": promoted,
            "example_tokens": common,
        }

    def _label_summaries(self, features, check=None) -> dict:
        self._check_open()
        keys = {}
        for count, item in enumerate(features, 1):
            if count > LABEL_FEATURES:
                raise ValueError("feature labels accept at most 512 requests")
            if not isinstance(item, (tuple, list)) or len(item) != 2:
                raise ValueError("feature labels require layer and feature pairs")
            keys[self._feature_key(*item)] = None
        result = {key: self._summaries[key] for key in keys if key in self._summaries}
        missing = [key for key in keys if key not in result]
        if missing:
            output = _output_embedding_weight(self.model)
            size = max(8, output.element_size())
            workspace = len(missing) * (4 * output.shape[1] + 16 * min(LABEL_VOCAB_CHUNK, output.shape[0])) * size + 64_000_000
            self.memory.check("feature labels admission")
            if self.memory.peak + workspace > self.memory.limit:
                raise CleanStop("feature label allocation exceeds the process memory limit")

            def progress(stage):
                self.memory.check(stage, force=False)
                if check is not None:
                    check(stage)

            promoted = self._promoted_many(missing, check=progress)
            for (layer, feature), tokens in zip(missing, promoted):
                progress("feature label examples")
                result[layer, feature] = self._summary(layer, feature, tokens)
            self.memory.check("feature labels complete")
        if check is not None:
            check("feature labels complete")
        for key in keys:
            self._summaries[key] = result[key]
            self._summaries.move_to_end(key)
            if len(self._summaries) > LABEL_FEATURES:
                self._summaries.popitem(last=False)
        return result

    def labels(self, features, *, check=None) -> dict:
        return {key: value["label"] for key, value in self._label_summaries(features, check).items()}

    def show(self, layer: int, feature: int) -> dict:
        return deepcopy(self._label_summaries([(layer, feature)])[layer, feature])

    def examples(self, layer: int, feature: int, limit: int = TOP_EXAMPLES) -> list[dict]:
        self._check_open()
        key = self._feature_key(layer, feature)
        _positive_integer(limit, "limit", TOP_EXAMPLES, minimum=0)
        if limit == 0:
            return []
        entry = self._cache.get(key)
        if entry is None:
            entry = {}
            self._cache[key] = entry
        self._cache.move_to_end(key)
        while len(self._cache) > CACHE_FEATURES:
            self._cache.popitem(last=False)
        if "examples" not in entry:
            rows = self._windows(layer, feature)
            if rows:
                self.memory.check("example windows admission")
                device = next(self.model.parameters()).device
                pad = getattr(self.tokenizer, "pad_token_id", None)
                pad = 0 if pad is None else int(pad)
                ids = torch.full((len(rows), WINDOW_TOKENS), pad, dtype=torch.long, device=device)
                for r_idx, row in enumerate(rows):
                    valid = [i for i in row["token_ids"] if i is not None]
                    ids[r_idx, :len(valid)] = torch.tensor(valid, dtype=torch.long, device=device)
                with _device_scope(device), torch.inference_mode():
                    acts_map = _encode_batch_layers(self.model, self.dictionary, ids, layers=(layer,))
                    vals = acts_map[layer][..., feature].float().cpu()
                    if not torch.isfinite(vals).all().item():
                        raise ValueError("index window activations must be finite")
                    vals_list = vals.tolist()
                self.memory.check("example windows complete")
                for row, values_row in zip(rows, vals_list):
                    it = iter(values_row)
                    row["activations"] = [next(it) if v else None for v in row["valid"]]
            entry["examples"] = rows
        return deepcopy(entry["examples"][:limit])


class LiveFeatureIndex(_PromotedLabelsMixin):
    """Zero-disk-setup index backed by ``Backend.top_examples`` and ``W_dec @ W_U``."""

    def __init__(self, backend, *, memory=None, allow_online: bool = False):
        self.backend = backend
        self.model = backend.model
        self.tokenizer = backend.tokenizer
        self.dictionary = backend.dictionary
        self.memory = memory
        self.allow_online = allow_online
        self.closed = False
        self._cache: OrderedDict = OrderedDict()
        self._summaries: OrderedDict = OrderedDict()
        dict_id = self.dictionary.metadata["dictionary_id"]
        self.metadata = {
            "version": INDEX_VERSION,
            "dictionary_id": dict_id,
            "layers": self.dictionary.metadata["layers"],
            "latents": self.dictionary.metadata["latents"],
            "index_hash": hashlib.sha256(f"live:{dict_id}".encode()).hexdigest(),
        }
        self._label_identity = ("caliper.live-feature-labels.v1", self.metadata["index_hash"])
        self._pressure_unregister = _register_index_pressure_handler(self)

    @property
    def label_identity(self):
        self._check_open()
        return self._label_identity

    def clear_cache(self) -> None:
        self._cache.clear()
        self._summaries.clear()

    def close(self) -> None:
        self.closed = True
        unregister = getattr(self, "_pressure_unregister", None)
        self._pressure_unregister = None
        if unregister is not None:
            unregister()
        self.clear_cache()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def labels(self, features, *, check=None) -> dict:
        self._check_open()
        keys = {}
        for count, item in enumerate(features, 1):
            if count > LABEL_FEATURES:
                raise ValueError("feature labels accept at most 512 requests")
            if not isinstance(item, (tuple, list)) or len(item) != 2:
                raise ValueError("feature labels require layer and feature pairs")
            keys[self._feature_key(*item)] = None
        result = {k: self._summaries[k] for k in keys if k in self._summaries}
        missing = [k for k in keys if k not in result]
        if missing:
            promoted = self._promoted_many(missing, check=check)
            for key, toks in zip(missing, promoted):
                result[key] = "Output: " + " | ".join(t["token"] for t in toks)
        if check is not None:
            check("feature labels complete")
        for key in keys:
            self._summaries[key] = result[key]
            self._summaries.move_to_end(key)
            if len(self._summaries) > LABEL_FEATURES:
                self._summaries.popitem(last=False)
        return result

    def examples(self, layer: int, feature: int, limit: int = TOP_EXAMPLES) -> list[dict]:
        self._check_open()
        key = self._feature_key(layer, feature)
        _positive_integer(limit, "limit", TOP_EXAMPLES, minimum=0)
        if limit == 0:
            return []
        prompts_sig = tuple(self.backend.recent_prompts)
        cached = self._cache.get(key)
        if cached is None or cached[0] != prompts_sig:
            rows = self.backend.top_examples(layer, feature, limit=TOP_EXAMPLES, allow_online=self.allow_online)
            self._cache[key] = (prompts_sig, rows)
            self._cache.move_to_end(key)
            while len(self._cache) > CACHE_FEATURES:
                self._cache.popitem(last=False)
        else:
            self._cache.move_to_end(key)
            rows = cached[1]
        return deepcopy(rows[:limit])

    def show(self, layer: int, feature: int) -> dict:
        self._check_open()
        key = self._feature_key(layer, feature)
        promoted = self._promoted_many([key])[0]
        rows = self.examples(layer, feature, limit=TOP_EXAMPLES)
        freq: Counter = Counter(
            tok_id for r in rows for tok_id in r["token_ids"] if tok_id is not None
        )
        common = [
            {"token_id": int(i), "token": self._token(int(i)), "count": c}
            for i, c in sorted(freq.items(), key=lambda it: (-it[1], it[0]))[:3]
        ]
        label = "Output: " + " | ".join(t["token"] for t in promoted)
        label += " / Examples: " + (" | ".join(t["token"] for t in common) or "none")
        maximum = max((float(r["activation"]) for r in rows), default=0.0)
        return {
            "layer": layer,
            "feature": feature,
            "label": label,
            "count": len(rows),
            "maximum": maximum,
            "promoted_tokens": promoted,
            "example_tokens": common,
        }
