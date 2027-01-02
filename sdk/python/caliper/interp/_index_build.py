"""Create a feature index on disk and define its record format.

The caller owns the model thread. A failed build removes its staging directory.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil

import numpy as np
import torch

from .. import _device
from .._autorelease_mac import autorelease_scope as _device_scope

INDEX_VERSION = 1
TOP_EXAMPLES = 16
MAX_TOKENS = 2_000_000
_TABLE = np.dtype([("activation", "<f8"), ("offset", "<i8")])
_DOCUMENT = np.dtype([("id", "S128"), ("start", "<i8"), ("length", "<i8"), ("truncated", "?")])
# The reader maps the same four files that the manifest identifies by hash.
INDEX_FOLDER = "index"
MANIFEST = "index.json"
TABLE_FILE = "table.npy"
COUNTS_FILE = "counts.npy"
TOKENS_FILE = "tokens.bin"
DOCUMENTS_FILE = "documents.bin"
# Token IDs on disk are unsigned 32-bit integers in little-endian order.
TOKEN_DTYPE = np.dtype("<u4")
LAYERS = "layers"
LATENTS = "latents"
INDEX_HASH = "index_hash"


def _json(value) -> str:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)


def _hash_file(path) -> str:
    digest = hashlib.sha256()
    with Path(path).open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _tokenizer_hash(tokenizer, vocab: int) -> str:
    """Include token text, special IDs, and the tokenizer pipeline when available."""
    digest = hashlib.sha256()
    backend = getattr(tokenizer, "backend_tokenizer", None)
    if backend is not None:
        digest.update(backend.to_str().encode())
    digest.update(_json([getattr(tokenizer, name, None) for name in ("bos_token_id", "eos_token_id", "pad_token_id")]).encode())
    for token_id in range(vocab):
        digest.update(_json([token_id, tokenizer.convert_ids_to_tokens(token_id)]).encode())
    return digest.hexdigest()


def _positive_integer(value, name: str, maximum: int | None = None, minimum: int = 1) -> int:
    if type(value) is not int or value < minimum or (maximum is not None and value > maximum):
        raise ValueError(f"invalid {name}")
    return value


def _vocab_size(model) -> int:
    cfg = getattr(model, "cfg", None) or getattr(model, "config", None)
    vocab = getattr(cfg, "d_vocab", None) or getattr(cfg, "vocab_size", None)
    if isinstance(vocab, int) and vocab > 0:
        return vocab
    return int(_output_embedding_weight(model).shape[0])


def _output_embedding_weight(model) -> torch.Tensor:
    if hasattr(model, "W_U"):
        # TransformerLens W_U has shape (d_model, d_vocab); transpose to (d_vocab, d_model).
        return model.W_U.T
    get_out = getattr(model, "get_output_embeddings", None)
    if callable(get_out):
        return get_out().weight
    return model.lm_head.weight


def _stable_topk(values: torch.Tensor, offsets: torch.Tensor, k: int = TOP_EXAMPLES):
    """Select top-k rows with deterministic smallest-offset tie breaking."""
    if values.ndim != 2 or values.shape[1] == 0:
        raise ValueError("topk requires nonempty feature rows")
    if not torch.isfinite(values).all().item():
        raise ValueError("index activations must be finite")
    offsets = torch.broadcast_to(offsets, values.shape)
    take = min(k, values.shape[1])
    best, indices = values.topk(take, dim=1)
    threshold = best.min(dim=1, keepdim=True).values
    best_offsets = offsets.gather(1, indices)
    boundary = values == threshold
    sentinel = torch.iinfo(torch.int64).max
    tied_offsets = torch.where(boundary, offsets, sentinel)
    tied, tied_indices = tied_offsets.topk(take, dim=1, largest=False)
    tied_values = values.gather(1, tied_indices).masked_fill(tied == sentinel, -torch.inf)
    best = best.masked_fill(best == threshold, -torch.inf)
    candidates = torch.cat((best, tied_values), dim=1).to(_device.HOST).double().numpy()
    locations = torch.cat((best_offsets, tied), dim=1).to(_device.HOST).numpy()
    order = np.lexsort((locations, -candidates), axis=1)[:, :take]
    selected = np.take_along_axis(candidates, order, axis=1)
    selected_offsets = np.take_along_axis(locations, order, axis=1)
    return selected, selected_offsets


class _TopTable:
    def __init__(self, folder: Path, layers: int, features: int):
        try:
            self.table = np.lib.format.open_memmap(
                folder / TABLE_FILE, mode="w+", dtype=_TABLE, shape=(layers, features, TOP_EXAMPLES)
            )
            self.table["activation"] = 0
            self.table["offset"] = -1
            self.counts = np.lib.format.open_memmap(
                folder / COUNTS_FILE, mode="w+", dtype="<u8", shape=(layers, features)
            )
            self.counts[:] = 0
        except BaseException:
            self.close()
            raise

    def update(self, layer: int, activations: torch.Tensor, start: int) -> None:
        values = activations.reshape(-1, activations.shape[-1]).T
        positions = torch.arange(start, start + values.shape[1], device=values.device)
        best, offsets = _stable_topk(values, positions)
        old = self.table[layer]
        candidates = torch.from_numpy(np.concatenate((old["activation"], best), axis=1))
        locations = torch.from_numpy(np.concatenate((old["offset"], offsets), axis=1))
        best, offsets = _stable_topk(candidates, locations)
        valid = best > 0
        old["activation"] = np.where(valid, best, 0)
        old["offset"] = np.where(valid, offsets, -1)
        self.counts[layer] += (values > 0).sum(dim=1).to(_device.HOST).numpy().astype(np.uint64)

    def flush(self) -> None:
        self.table.flush()
        self.counts.flush()

    def close(self) -> None:
        for name in ("table", "counts"):
            value = getattr(self, name, None)
            setattr(self, name, None)
            mapping = getattr(value, "_mmap", None)
            if mapping is not None:
                mapping.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def __del__(self):
        self.close()


def _encode_batch_layers(model, dictionary, ids: torch.Tensor, layers=None) -> dict[int, torch.Tensor]:
    """Run ``model`` on ``ids`` ``(B, T)`` and return ``{layer: encoded_acts}``."""
    covered = getattr(dictionary, "covered_layers", tuple(range(dictionary.metadata["layers"])))
    target_layers = covered if layers is None else tuple(layers)
    if dictionary.kind == "transcoder":
        in_hook = dictionary.raw.feature_input_hook
        hook_map = {l: f"blocks.{l}.{in_hook}" for l in target_layers}
    else:
        hook_map = {l: str(dictionary.raw[l].cfg.metadata.hook_name) for l in target_layers}
    _, cache = model.run_with_cache(ids, prepend_bos=False, names_filter=list(hook_map.values()))
    return {l: dictionary.encode(l, cache[h]) for l, h in hook_map.items()}


def build_index(
    dictionary_path,
    documents,
    *,
    model,
    tokenizer,
    dictionary,
    provenance: dict,
    max_tokens: int = MAX_TOKENS,
    context_length: int = 256,
    memory_guard=None,
    memory=None,
) -> dict:
    """Index ``(document_id, token_ids)`` pairs into an on-disk ``FeatureIndex`` folder."""
    _positive_integer(max_tokens, "max_tokens", MAX_TOKENS)
    _positive_integer(context_length, "context_length", 256)
    if not isinstance(provenance, dict) or not provenance:
        raise ValueError("index requires text partition provenance")
    _json(provenance)
    if model.training:
        raise ValueError("index requires a model in eval mode")
    check = memory_guard if memory_guard is not None else lambda stage: None
    root = Path(dictionary_path)
    out_dir = root / INDEX_FOLDER
    if out_dir.exists():
        raise ValueError("the dictionary already has an index folder")
    staging = root / (INDEX_FOLDER + ".tmp")
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)

    vocab = _vocab_size(model)
    n_layers = int(dictionary.metadata["layers"])
    n_latents = int(dictionary.metadata["latents"])
    device = next(model.parameters()).device
    seen_ids: set[str] = set()
    doc_records = []
    total_tokens = 0

    try:
        with _TopTable(staging, n_layers, n_latents) as top, (staging / TOKENS_FILE).open("wb") as tok_out:
            for item in documents:
                check("document")
                if not isinstance(item, (tuple, list)) or len(item) != 2:
                    raise ValueError("each document must be a (document_id, token_ids) pair")
                doc_id, raw_tokens = item
                if not isinstance(doc_id, str) or not doc_id or len(doc_id.encode("utf-8")) > 128 or "\x00" in doc_id:
                    raise ValueError("document_id must be 1 to 128 UTF-8 bytes without NUL")
                if doc_id in seen_ids:
                    raise ValueError(f"duplicate document_id {doc_id!r}")
                seen_ids.add(doc_id)
                tok_list = list(raw_tokens)
                if not tok_list:
                    raise ValueError("indexed documents must not be empty")
                if any(type(t) is not int or not 0 <= t < vocab for t in tok_list):
                    raise ValueError("document contains an out-of-vocabulary token")
                remaining = max_tokens - total_tokens
                if remaining <= 0:
                    break
                truncated = len(tok_list) > remaining
                if truncated:
                    tok_list = tok_list[:remaining]
                doc_start = total_tokens
                tok_out.write(np.asarray(tok_list, dtype=TOKEN_DTYPE).tobytes())
                for seg_start in range(0, len(tok_list), context_length):
                    check("before batch")
                    chunk = tok_list[seg_start:seg_start + context_length]
                    ids = torch.tensor([chunk], dtype=torch.long, device=device)
                    with _device_scope(device), torch.inference_mode():
                        acts_by_layer = _encode_batch_layers(model, dictionary, ids)
                        for layer, acts in acts_by_layer.items():
                            top.update(layer, acts[0], doc_start + seg_start)
                    check("model batch")
                total_tokens += len(tok_list)
                doc_records.append((doc_id.encode("utf-8"), doc_start, len(tok_list), truncated))
                if total_tokens >= max_tokens:
                    break

            check("table")
            top.flush()

        doc_arr = np.array(doc_records, dtype=_DOCUMENT) if doc_records else np.empty((0,), dtype=_DOCUMENT)
        with (staging / DOCUMENTS_FILE).open("wb") as doc_out:
            doc_out.write(doc_arr.tobytes())

        check("before completion")
        tok_hash = _tokenizer_hash(tokenizer, vocab)
        files = (TABLE_FILE, COUNTS_FILE, TOKENS_FILE, DOCUMENTS_FILE)
        file_hashes = {name: _hash_file(staging / name) for name in files}
        index_hash = hashlib.sha256(_json({
            "dictionary_id": dictionary.metadata["dictionary_id"],
            "tokenizer_hash": tok_hash,
            "files": file_hashes,
        }).encode()).hexdigest()
        manifest = {
            "version": INDEX_VERSION,
            "dictionary_id": dictionary.metadata["dictionary_id"],
            LAYERS: n_layers,
            LATENTS: n_latents,
            "tokens": total_tokens,
            "documents": len(doc_records),
            "context_length": context_length,
            "tokenizer_hash": tok_hash,
            "provenance": provenance,
            "files": file_hashes,
            INDEX_HASH: index_hash,
        }
        (staging / MANIFEST).write_text(_json(manifest) + "\n", encoding="utf-8")
        os.replace(staging, out_dir)
        return manifest
    except BaseException:
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)
        raise
