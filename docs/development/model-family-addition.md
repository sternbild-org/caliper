# Model Family Addition

The interpretability runtime in Caliper Py (`sdk/python/caliper/interp/`) isolates model weights, tokenizers, sparse dictionaries, and attribution passes inside Python processes. Caliper App and Caliper Web render only published tensors and bounded JSON replies. New model families and sparse dictionary adapters use `Backend`, `DictionaryView`, memory checks, probe discovery, feature indexes, attribution graphs, and wire RPC.

## Model and Dictionary Adapters

`sdk/python/caliper/interp/_backend.py` provides `load_backend()`, `Backend`, and `DictionaryView` as the unified entry point over `transformer-lens`, `circuit-tracer`, and `sae-lens`. At import time, the module sets `os.environ.setdefault("TRANSFORMERLENS_ALLOW_MPS", "1")` so TransformerLens permits Apple Silicon MPS execution. `default_device()` selects CUDA, MPS, or CPU explicitly.

`load_backend()` supports two load paths (transcoder circuits and standalone SAEs) and the `tiny-lm` fixture, while `make_tiny_sae_backend()` builds the offline SAE fixture directly:

<!-- by hand: In sdk/python/caliper/interp/_backend.py, load_backend selects the model, dictionary and load sequence. make_tiny_backend and make_tiny_sae_backend construct the offline fixtures. -->
| Load Path | Model Class | Dictionary Class | Staging Rule |
|---|---|---|---|
| Transcoder circuit path | `TransformerLensReplacementModel` | `TranscoderSet` | Local HF model loads with `low_cpu_mem_usage=True` and `local_files_only=True`, and transcoders use `lazy_decoder=True` |
| Standalone SAE path | `HookedTransformer` | `sae_lens.SAE` | `SAE.load_from_disk()` or `SAE.from_pretrained()` stages on `device="cpu"` before `.to(device, dtype)` |
| Offline transcoder fixture | `make_tiny_backend()` | JumpReLU `TranscoderSet` | Deterministic 2-layer `tiny-lm` (`d_model=16`, `n_features=32`, `d_vocab=128`) on CPU |
| Offline SAE fixture | `make_tiny_sae_backend()` | `StandardSAE` | Deterministic 2-layer `tiny-sae-lm` staged on CPU before device transfer |

All TransformerLens loads pass `fold_ln=False`, `center_writing_weights=False`, and `center_unembed=False` (plus `fold_value_biases=False` for standalone `HookedTransformer`). Those flags keep hook coordinates aligned with original model semantics. `DictionaryView` exposes uniform `metadata`, `encode()`, `encoder_matrix()`, and lazy `decoder_vectors()` (`_DecoderRowProxy` over `_get_decoder_vectors`) across both `TranscoderSet` (`layers.<l>.mlp_in` to `layers.<l>.mlp_out`) and `SAE` (`blocks.<l>.hook_resid_pre` or hook metadata). After each load stage, `load_backend()` calls `_release_buffers()` and checks the active `MemoryGuard`.

Follow these steps to add a model family or dictionary adapter:

1. Add a load path in `load_backend()` (`sdk/python/caliper/interp/_backend.py`) with staged CPU load and `MemoryGuard` checks.
2. Wrap the new dictionary in `DictionaryView` with `metadata`, `encode()`, `encoder_matrix()`, and lazy `decoder_vectors()`.
3. Add each new semantic probe name to `[probes]` in `registry/commands.toml`. Give it the hook of the model in `sdk/python/caliper/_ablate.py`, and add its intervention delta path to `Backend.intervene_logits()`.
4. Add an offline CPU fixture beside `make_tiny_backend()` and `make_tiny_sae_backend()` in `sdk/python/caliper/interp/_backend.py`.
5. Add CPU tests under `tests/commands/interp/` that follow the [Test Rules](testing.md#test-rules).

## Memory Checks

For hosted inference, `load_resources()` in `_hosted_resources.py` checks memory before it calls `load_backend()`. Only the `tiny-lm` fixture skips this check.
If memory use already exceeds the budget, `MemoryGuard` raises `CleanStop` before the backend can allocate weights.
The check does not inspect local checkpoint headers or estimate how much memory the weights need.
The backend uses the same guard after it loads the model and after it loads the dictionary.

`MemoryGuard` in `_memory.py` uses the explicit `memory_limit_gb` value or the budget from `caliper._machine_budget`.
[Interpretability Memory Budgets](platform-and-memory.md#interpretability-memory-budgets) gives the limits for each device.

Every MPS forward pass, sweep batch, and decoder lookup runs inside `autorelease_scope()`, which pushes and pops an Objective-C autorelease pool via `libobjc.A.dylib`. Multi-batch attribution passes also enter `buffer_batch_pool_scope()`, which drains Metal pools around `circuit_tracer` batch frames and synchronizes MPS after each batch. `_release_buffers()` in `sdk/python/caliper/interp/_backend.py` pairs `gc.collect()` with `torch.mps.synchronize()` and `torch.mps.empty_cache()`.

## Probe Discovery and Interventions

`sdk/python/caliper/_ablate.py` discovers intervention points through `points(model)` and installs live hooks through `InterventionExecutor`. For `HookedTransformer` models, `_tl_semantic_map()` exposes semantic probes `layers.<l>.resid_pre`, `layers.<l>.attn_out`, `layers.<l>.attn_pattern`, `layers.<l>.mlp_out`, and `layers.<l>.mlp_in` (when `cfg.use_hook_mlp_in` is true). `points()` also lists every named submodule plus attention heads (`blocks.<l>.attn#H` via `hook_z` or linear projections `out_proj`, `o_proj`, `c_proj`, `proj`). Attention pattern hooks (`attn_pattern` and `hook_pattern`) stay strictly read-only.

`InterventionExecutor` validates and executes five operations: `ablate`, `add`, `scale`, `clamp`, and `patch`, while `steer` stays reserved with `intervene.op_reserved`. Feature operations (`clamp` and `scale`) group per layer inside `_FeatureLayerGroup` (`sdk/python/caliper/interp/_features.py`) with ordered last-edit-wins semantics at shared coordinates. For `TranscoderSet`, edits project touched feature deltas (`deltas @ dec_vecs`) onto `mlp_out` or call `ReplacementModel.feature_intervention()`. For standalone `SAE` hooks, `_run_sae()` and `Backend.intervene_logits()` compute `output + (sae.decode(acts_mod) - sae.decode(acts))`. That delta form adds exact zero when no feature changes, and keeps exact identity logits with zero SAE reconstruction error.

`Output` in `sdk/python/caliper/interp/_output.py` runs clean-versus-steered comparisons and greedy continuations. `Output.compare()` evaluates clean row zero and steered row one via `interventions.rows([1])` or `Backend.intervene_logits()`. It selects the top 10 tokens and keeps both argmax winners. Then it publishes `live:output.probs`, `live:output.tokens`, and `live:output.label_text` (63 UTF-8 bytes plus zero terminator in 16 `uint32` words) atomically. `Output.generate()` produces paired 24-token greedy continuations (`max_new_tokens = 24`) for baseline and steered rows and preserves permanent model hooks.

## Feature Indexes

`sdk/python/caliper/interp/_index.py` supports offline memory-mapped corpus indexes (`FeatureIndex`) and zero-disk live scans (`LiveFeatureIndex`). Both inherit `_PromotedLabelsMixin`, which scores `W_dec @ W_U` in `LABEL_VOCAB_CHUNK = 4096` chunks to compute top promoted token labels. The mixin bounds LRU caches at `CACHE_FEATURES = 256` example entries and `LABEL_FEATURES = 512` summaries.

`FeatureIndex` resolves a folder via `FeatureIndex.resolve()` (`path`, `path/index`, or adjacent `path.parent/index`) and memory-maps five files:

- `index.json`: version 1 manifest with `dictionary_id`, `layers`, `latents`, `tokenizer_hash`, `provenance`, SHA-256 file hashes, and `index_hash`.
- `table.npy`: structured `<f8` activation and `<i8` offset array of shape `(layers, features, 16)`.
- `counts.npy`: `<u8` positive-activation counts of shape `(layers, features)`.
- `tokens.bin`: flat `<u4` corpus token ID stream.
- `documents.bin`: fixed records with 128-byte UTF-8 document IDs, token start offsets, lengths, and truncation flags.

`tools/interp/build_index.py` builds or queries `FeatureIndex` folders up to `MAX_TOKENS = 2_000_000` tokens (`context_length <= 256`, machine-derived memory budget by default). Input sources accept `--text-jsonl`, `--local-dataset-manifest`, or FineWeb streams (`tools/interp/text_stream.py`). Builds write into `index.tmp`, replace `index` atomically on completion, and check `StopControl` (`sdk/python/caliper/interp/_memory.py`).

When no on-disk index exists, `LiveFeatureIndex` backs `show()` and `examples()` through `Backend.top_examples()`, while `labels()` computes promoted-token labels through `_promoted_many()`. If `allow_online=True`, `neuronpedia_id` is set, and `CALIPER_AGENT_OFFLINE != "1"`, `top_examples()` queries `sae_lens.analysis.neuronpedia_integration.get_neuronpedia_feature()`. Otherwise it runs a bounded min-heap scan across `recent_prompts` and `DEFAULT_CORPUS` to return up to 16 centered 33-token windows (`WINDOW_TOKENS = 33`).

## Attribution Graphs and Patching

`Tracer` and `Graph` in `sdk/python/caliper/interp/_graph.py` wrap `Backend.attribute_and_prune()` over `circuit_tracer.attribute()`. `Backend.tokenize()` caps prompts at 32 tokens, and `_graph.py` defines `TOKEN_CAP = 32`. After attribution completes, the backend moves the graph to CPU, calls `_release_buffers()`, and runs `prune_graph()`. `sdk/python/caliper/_trace_defaults_gen.py` supplies the default pruning thresholds (`0.8` for nodes and `0.98` for edges) from the attribution trace command in `registry/commands.toml`.

`Tracer` keeps a 16-entry LRU cache keyed by prompt, active intervention signature, limits, thresholds, and label identity. `Graph.build()` allocates fixed-capacity device tensors at two tiers: `(NODE_CAP = 512, EDGE_CAP = 8192)` or `(LARGE_NODE_CAP = 8192, LARGE_EDGE_CAP = 262144)`. `Graph.publish()` atomically publishes `live:trace.counts`, `trace.node_i`, `trace.node_f`, `trace.edge_i`, `trace.edge_f`, `trace.label_text`, `trace.probs`, `trace.logit_tokens`, and `trace.logit_label_text`. `Graph.read()` serves bounded JSON pages (up to 256 nodes and 256 edges per page) from CPU lists with no GPU readbacks.

`validate_trace()` in `sdk/python/caliper/interp/_validate.py` verifies attribution faithfulness on the traced prompt and intervention state. It selects up to 10 most influential active features and zero-clamps each individually via `Backend.intervene_logits()`. For each clamp, it measures the demeaned target logit shift and inverts `output_logits_soft_cap` via `atanh` when active. Validation checks tie-corrected `spearman()` correlation (`>= 0.6`) and sign agreement (`>= 8` of 10).

`patch_sweep()` in `sdk/python/caliper/interp/_sweep.py` calls `Backend.patch_sweep()` to sweep `hook_resid_pre` across equal-length clean and corrupted prompts. Each forward pass batches at most `batch_size = 32` `(layer, position)` cells, computes normalized logit-difference recovery for `positive_token` minus `negative_token`, and publishes `live:patch.grid`.

## Wire RPC and Hosted Inference

`InterpretationService` (`sdk/python/caliper/interp/_service.py`) bridges the Caliper Net wire protocol (version 3.2) `CONTROL` op `interpret` messages to step-boundary model execution. `sdk/python/caliper/_interpret_protocol.py` enforces version `1`, 256 KiB payloads, 4,096-byte strings, and depth 8. Its methods are `run.eval` and the commands of the `feature`, `trace` and `patch` groups in the [MCP Command Reference](../reference/mcp-commands.md).

The service answers `trace.status` synchronously and queues up to 32 deferred requests. A full queue refuses a request with `interpret.busy`. While a trace waits or runs, the service refuses a second `trace.run` with the same code. `submit()` returns `queued` immediately on the network thread, and `step()` runs queued work on the model thread at the next checkpoint. Publication methods execute inside `_publication_scope()` watch leases so watch replacements abort stale writes with `interpret.watch_changed`. Any `CleanStop` latches failure across every queued reply.

The entry point `sdk/python/caliper/interp/_entry.py` starts `HostedInference` from `_hosted.py`.
`_hosted_resources.py` supplies `load_resources()` and `fixture_resources()`.
`HostedInference.start()` registers `HostedService` from `_hosted_service.py` before the weights load.
Thus viewers receive progress through `output.status` and `output.progress`.
The service exposes writable parameters (`prompt`, `selected_node`, `clamp`, `retrace`), read-only output parameters (`clamp.status`, `output.baseline`, `output.steered`), and actions (`run`, `generate`, `reset`, `apply_clamp`). It also registers `dallas.cell<n>` preset actions when `CALIPER_PRESET_MANIFEST` names a manifest file on a 26-layer transcoder with at least 16,384 latents.

Managed runs and hosted inference use `checkpoint_metadata()` in `sdk/python/caliper/_inference_checkpoint.py` to check the same JSON format.
The [product limits](../reference/limits.md) bound the size of the checkpoint and the number of values that the check visits.
At each step boundary, the run updates traces, output bars, examples and generated text.

The deterministic CPU fixture suite in `tests/commands/interp/` (19 test files, zero network downloads) covers model families and interpretability. This command runs it:

<!-- recipe -->
```bash
pytest -q tests/commands/interp -m "not local_model and not gpu" --strict-markers
```
