---
kind: concept
---

# Interpretability Layer

The `caliper.interp` subpackage in Caliper Py connects live tensors, GPU pieces, and controls over the Caliper Net wire protocol version 3.2 to `transformer-lens`, `circuit-tracer`, and `sae-lens`. Models, transcoders, and sparse autoencoders stay inside the Python process on the compute device. Caliper App and Caliper Web render attribution graphs, feature examples, next-token bars, and activation patch grids.

```mermaid
flowchart TB
    backend["Backend (HookedTransformer / ReplacementModel)"]
    dict["DictionaryView (TranscoderSet / SAE)"]
    index["FeatureIndex / LiveFeatureIndex"]
    tracer["Tracer and Graph"]
    output["Output (Clean vs Steered)"]
    sweep["patch_sweep"]
    service["InterpretationService / HostedInference"]

    backend --> dict
    backend --> tracer
    dict --> tracer
    dict --> index
    backend --> output
    backend --> sweep
    tracer -->|live:trace.*| service
    index -->|live:examples.*| service
    output -->|live:output.*| service
    sweep -->|live:patch.grid| service
```

The service publishes example tensors from index records. Graphs and output comparisons publish their own tensors to the live catalog.
The publishers, pending imports and hosted display share the names in `sdk/python/caliper/_publish.py`.
Only `patch.grid` can wait for a patch sweep. A separate row or column import fails because no sweep publishes those tensors.

## Backends and Dictionaries

Caliper Py checks the imports of the `interp` extra in `pyproject.toml` before it loads the backend.
Direct calls to the backend and `LiveFeatureIndex` use local examples by default.

`caliper.interp.load_backend(model_ref, dictionary_ref=None, *, sae_id=None, device=None, dtype=None)` builds a staged `Backend` over `transformer-lens`, `circuit-tracer`, and `sae-lens`. The backend sets `TRANSFORMERLENS_ALLOW_MPS=1` only if the variable has no value in the environment. The default device for pretrained models is MPS when CUDA is unavailable and MPS is available. The small offline fixture defaults to CPU. `Backend` disables weight folding and centering so forward logits match reference model outputs.

Two model paths share one uniform interface:

- **Transcoder path:** When `dictionary_ref` names a transcoder hub alias, a `TranscoderSet`, or a local transcoder directory, `load_backend` builds a staged `TransformerLensReplacementModel`.
- **Sparse autoencoder path:** When `dictionary_ref` names a `sae-lens` release with `sae_id` or a local SAE directory, `load_backend` loads a `HookedTransformer`. It then stages the `SAE` on CPU before moving it to the target device.

For offline tests without downloads, `load_backend("tiny-lm")`, `make_tiny_backend()`, and `make_tiny_sae_backend()` build deterministic two-layer models and dictionaries in memory.

`backend.dictionary` wraps either a `TranscoderSet` or an `SAE` behind `DictionaryView`. That wrapper provides uniform `metadata` (layer count, latent width, kind, dictionary ID), `encode(layer, x)` for latent activations, and lazy `decoder_vectors(layer, ids)` lookup so full decoder matrices never materialize unnecessarily.

## Feature Indexes

Caliper resolves feature summaries, promoted tokens, and ranked 33-token activation windows through two interchangeable index classes:

- **`FeatureIndex`** reads `index.json` as text and maps `table.npy`, `counts.npy` and the nonempty binary files `tokens.bin` and `documents.bin` for read access. It validates dimensions against `dictionary.metadata` and serves `show()` with zero model forward passes. On a cache miss with indexed windows, `examples()` runs one forward pass over those windows to compute per-token activations. `FeatureIndex.resolve(path)` checks an explicit index directory, a nested `<dictionary>/index` folder, and a local sibling `<dictionary>/../index` folder in that order.
- **`LiveFeatureIndex`:** Runs with zero disk index. With `allow_online=True` and a `neuronpedia_id`, it can fetch Neuronpedia examples unless `CALIPER_AGENT_OFFLINE=1`. Offline or on unindexed transcoders, it scans recorded prompts with a bounded min-heap, zeros BOS positions, and ranks up to 16 top 33-token windows in memory.

For each of up to 16 ranked windows, the service selects valid tokens at indices 4 through 28. It publishes the results in the five `live:examples.*` tensors for `token_strip@1` ([Example Panel Bindings](../agents/interpretation.md#example-panel-bindings)).

The index writer in `sdk/python/caliper/interp/_index_build.py` declares the file names and the shared manifest keys. The reader also accepts the earlier key `features` for the latent count. Live and saved examples use the same window fields. Saved examples retain the document truncation flag. A text token can be valid even when the tokenizer has no single ID for it.

## Attribution Graphs and Publication

The tracer and the backend use the full feature budget of the attribution trace command by default.
A direct trace without an ID gets the first ID of a new tracer.
Both graph paths report the same completeness fields. A trace with only logits reports zero for feature and edge counts and attribution scores.

`Tracer(model, tokenizer, dictionary, backend=backend)` computes pruned attribution circuits for prompts up to 32 tokens (including BOS, with longer inputs refused rather than truncated). `Tracer.trace(prompt)` runs `circuit_tracer.attribute`, moves graph data to CPU, runs `prune_graph`, and wraps the result in a `Graph`. Default settings keep up to 10 logit targets (`desired_logit_prob=0.95`), up to 5,000 feature targets, `node_threshold=0.8`, and `edge_threshold=0.98`. After each four batches of features, the tracer ranks the remaining features again (`update_interval=4`). The pruning defaults and the interval come from the attribution trace command in `registry/commands.toml`, and callers pass explicit values for another graph. `Tracer` maintains a 16-entry cache keyed by prompt, active interventions, thresholds, and label index identity.

`Graph.publish()` uses `_publish_many` to publish the fixed-capacity `live:trace.*` tensors as a group. The table lists the inputs of `attribution_graph@1`. The tensor `live:trace.counts` supplies the input `graph_counts`. Each other tensor has the name of its input.

<!-- BEGIN checked registry inputs attribution_graph@1 -->
| Input | Type | Rank | Title and Dimensions | Contents |
|---|---|---|---|---|
| `graph_counts` | `i32` | 1 | Trace Counts (4) | Node count, edge count, token count, layer count |
| `node_i` | `i32` | 2 | Node Integers | Node kind (`0` token, `1` feature, `2` error, `3` logit), layer, position, feature or token ID |
| `node_f` | `f32` | 2 | Node Values | Activation, influence, top-logit effect, reserved |
| `edge_i` | `i32` | 2 | Edge Indices | Source row, target row |
| `edge_f` | `f32` | 2 | Edge Values | Edge weight, normalized weight |
| `label_text` | `u32` | 2 | Packed UTF-8 Labels | Packed UTF-8 prompt and node labels |
<!-- END checked registry inputs attribution_graph@1 -->

The graph allocates space for `N` nodes and `E` edges. The `counts` tensor has shape `(4,)`. Both `node_i` and `node_f` have shape `(N, 4)`. Both `edge_i` and `edge_f` have shape `(E, 2)`. The `label_text` tensor has shape `(32 + N, 16)`.

Graphs up to 512 nodes and 8,192 edges use `(512, 8192)` tensor capacities, and larger graphs up to 8,192 nodes and 262,144 edges use `(8192, 262144)`. Every publication binds to the current `caliper.watch()` lease. If the watched model changes mid-request, publication refuses atomically with `interpret.watch_changed` so viewers never observe mixed tensor groups.

## Steered Outputs and Patching

The sweep and the backend use the same batch size by default.
The sweep returns the measurements from the backend and a live binding in place of the grid tensor.

`Output(backend, interventions)` evaluates clean versus steered next-token distributions and greedy continuations without mutating permanent replacement hooks. On a `ReplacementModel`, pure feature `clamp` and `scale` edits call `ReplacementModel.feature_intervention` directly. On a standalone `HookedTransformer` with an `SAE`, edits run in delta form (`x + (sae.decode(modified) - sae.decode(base))`) so zero-edit baselines match exact logits.

`Output.compare(prompt)` publishes the top 10 next tokens into `live:output.probs` `(2, 10)`, `live:output.tokens` `(10,)`, and `live:output.label_text` `(10, 16)` for `logit_bars@1`. `Output.generate(prompt)` generates 24 greedy baseline tokens alongside 24 greedy steered tokens.

`caliper.interp.patch_sweep(backend, interventions, clean_prompt=..., corrupted_prompt=..., metric=...)` runs a batched `hook_resid_pre` activation patching sweep across every `(layer, position)` cell. Clean and corrupted prompts must share equal token lengths within the 32-token cap, and `metric` names two distinct vocabulary IDs (`positive_token` and `negative_token`). Each forward pass evaluates up to 32 cells, and normalized recovery publishes as `live:patch.grid` `(layers, positions)` for `heat_grid@1`.

## Service and Hosted Inference

`InterpretationService` accepts trace and feature requests through `interpret` controls in Caliper Net 3.2. A patch sweep needs a handler for `patch.sweep`. Network threads validate requests and push them onto a bounded 32-item queue without running PyTorch code. At each `caliper.step()` boundary, the run thread executes queued requests, updates status, and replies with structured JSON or refusal codes.

`HostedInference` (`sdk/python/caliper/interp/_hosted.py`, launched by `ModelRunner` via `sdk/python/caliper/interp/_entry.py`) wraps one `Backend`, `FeatureIndex` or `LiveFeatureIndex`, `Tracer`, `Output`, `InterpretationService`, live parameters, and `.json` run checkpoints into an interactive managed inference session. `MemoryGuard` derives its budget from the active device and host RAM, and raises `CleanStop` when a check finds a larger use. Tool schemas and paging rules are in [Interpretation Tools](../agents/interpretation.md).
