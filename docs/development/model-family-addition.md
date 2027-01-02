# Model Family Addition

The interpretability runtime in Caliper Py (`sdk/python/caliper/interp/`) isolates model weights, tokenizers, sparse dictionaries, and attribution passes inside Python processes. Caliper App and Caliper Web render only published tensors and bounded JSON replies. New model families and sparse dictionary adapters use `Backend`, `DictionaryView`, memory checks, probe discovery, feature indexes, attribution graphs, and wire RPC.

## Model and Dictionary Adapters

`sdk/python/caliper/interp/_backend.py` defines `load_backend()` and `Backend`. It imports `DictionaryView` from `sdk/python/caliper/interp/_features.py`. At import, it calls `enable_transformer_backend()` in `sdk/python/caliper/_device.py`. The same device module supplies the preference for `default_device()`.

The dictionary source selects the model class for pretrained weights. The two offline fixtures use separate functions.

<!-- by hand: In sdk/python/caliper/interp/_backend.py, load_backend selects the model, dictionary and load sequence. make_tiny_backend and make_tiny_sae_backend construct the offline fixtures. -->
| Load Path | Model Class | Dictionary Class | Staging Rule |
|---|---|---|---|
| Transcoder circuit path | `TransformerLensReplacementModel` | `TranscoderSet` | Local models use `low_cpu_mem_usage=True` and `local_files_only=True`. The hub and safetensors loaders use `lazy_decoder=True`. |
| Standalone SAE path | `HookedTransformer` | `sae_lens.SAE` | `SAE.load_from_disk()` or `SAE.from_pretrained()` stages on `device="cpu"` before `.to(device, dtype)` |
| Offline transcoder fixture | `make_tiny_backend()` | JumpReLU `TranscoderSet` | Deterministic 2-layer `tiny-lm` (`d_model=16`, `n_features=32`, `d_vocab=128`) on CPU |
| Offline SAE fixture | `make_tiny_sae_backend()` | `StandardSAE` | The fixture creates `tiny-sae-lm` on the specified device. It prepares the SAE on the CPU. |

The pretrained TransformerLens calls use `fold_ln=False`, `center_writing_weights=False` and `center_unembed=False`. The standalone `HookedTransformer` also uses `fold_value_biases=False`. These flags preserve the hook coordinates of the model.

For a transcoder, `DictionaryView.decoder_vectors()` requests the selected rows through `_get_decoder_vectors()`. For an SAE, it reads those rows directly from `W_dec`.

Follow these steps to add a model family or dictionary adapter:

1. Add the load path to `load_backend()` in `sdk/python/caliper/interp/_backend.py`. For a local model, check how `_infer_official_tl_name()` identifies the architecture. After each load stage, call `_release_buffers()` and check the active `MemoryGuard`.
2. Add the dictionary to `DictionaryView` in `sdk/python/caliper/interp/_features.py`. Supply `metadata`, `encode()`, `encoder_matrix()` and `decoder_vectors()`. Select the input hook in `Backend.activations()` in `sdk/python/caliper/interp/_backend.py` and `_encode_batch_layers()` in `sdk/python/caliper/interp/_index_build.py`.
3. Add each new semantic probe to `[probes]` in `registry/commands.toml`. Run `python3 tools/registry/registry.py --write commands` to generate the constants in `sdk/python/caliper/_probes_gen.py`. Map each constant to its hook in `_TL_HOOKS` in `sdk/python/caliper/_ablate.py`. For feature interventions, update `Backend.intervene_logits()` in `sdk/python/caliper/interp/_backend.py` and the live hooks in `sdk/python/caliper/interp/_features.py`.
4. Add an offline CPU fixture beside `make_tiny_backend()` and `make_tiny_sae_backend()` in `sdk/python/caliper/interp/_backend.py`.
5. Add CPU cases to `tests/commands/interp/test_backend.py`. Check new probes in `sdk/python/tests/test_ablate.py`. Follow the [Test Rules](testing.md#test-rules).

## Memory Checks

For hosted inference, `load_resources()` in `_hosted_resources.py` checks memory before it calls `load_backend()`. Only the `tiny-lm` fixture skips this check.
If memory use already exceeds the budget, `MemoryGuard` raises `CleanStop` before the backend can allocate weights.
The check does not inspect local checkpoint headers or estimate how much memory the weights need.
The backend uses the same guard after it loads the model and after it loads the dictionary.

`MemoryGuard` in `_memory.py` uses the explicit `memory_limit_gb` value or the budget from `caliper._machine_budget`.
[Interpretability Memory Budgets](platform-and-memory.md#interpretability-memory-budgets) gives the limits for each device.

`autorelease_scope()` in `sdk/python/caliper/_autorelease_mac.py` supplies an autorelease pool for MPS work. Run each new forward pass, sweep batch and decoder lookup inside it. The attribution pass uses `buffer_batch_pool_scope()` in `sdk/python/caliper/interp/_memory.py`. The function `_release_buffers()` in `sdk/python/caliper/interp/_backend.py` calls `gc.collect()`. If MPS is available, the function also synchronizes it and clears its cache. It omits this step if the caller names a different device.

## Probe Discovery and Interventions

`sdk/python/caliper/_ablate.py` discovers intervention points through `points(model)` and installs live hooks through `InterventionExecutor`. For `HookedTransformer` models, `_tl_semantic_map()` exposes semantic probes `layers.<l>.resid_pre`, `layers.<l>.attn_out`, `layers.<l>.attn_pattern`, `layers.<l>.mlp_out`, and `layers.<l>.mlp_in` (when `cfg.use_hook_mlp_in` is true). `points()` also lists every named submodule plus attention heads (`blocks.<l>.attn#H` via `hook_z` or linear projections `out_proj`, `o_proj`, `c_proj`, `proj`). Attention pattern hooks (`attn_pattern` and `hook_pattern`) stay strictly read-only.

`InterventionExecutor` validates and executes five operations: `ablate`, `add`, `scale`, `clamp`, and `patch`, while `steer` stays reserved with `intervene.op_reserved`. Feature operations (`clamp` and `scale`) group per layer inside `_FeatureLayerGroup` (`sdk/python/caliper/interp/_features.py`) with ordered last-edit-wins semantics at shared coordinates. For `TranscoderSet`, edits project touched feature deltas (`deltas @ dec_vecs`) onto `mlp_out` or call `ReplacementModel.feature_intervention()`. For standalone `SAE` hooks, `_run_sae()` and `Backend.intervene_logits()` compute `output + (sae.decode(acts_mod) - sae.decode(acts))`. That delta form adds exact zero when no feature changes, and keeps exact identity logits with zero SAE reconstruction error.

`Output` in `sdk/python/caliper/interp/_output.py` runs clean-versus-steered comparisons and greedy continuations. `Output.compare()` evaluates clean row zero and steered row one via `interventions.rows([1])` or `Backend.intervene_logits()`. It selects the top 10 tokens and keeps both argmax winners. Then it publishes `live:output.probs`, `live:output.tokens`, and `live:output.label_text` (63 UTF-8 bytes plus zero terminator in 16 `uint32` words) atomically. `Output.generate()` produces paired 24-token greedy continuations (`max_new_tokens = 24`) for baseline and steered rows and preserves permanent model hooks.

## Feature Indexes

`sdk/python/caliper/interp/_index.py` supports offline memory-mapped corpus indexes (`FeatureIndex`) and zero-disk live scans (`LiveFeatureIndex`). Both inherit `_PromotedLabelsMixin`, which scores `W_dec @ W_U` in `LABEL_VOCAB_CHUNK = 4096` chunks to compute top promoted token labels. The mixin bounds LRU caches at `CACHE_FEATURES = 256` example entries and `LABEL_FEATURES = 512` summaries.

`resolve_index_dir()` checks `path` and `path/index`. If `path` exists, it also checks `path.parent/index`. The reader parses the JSON manifest and checks the dimensions against the dictionary. It uses memory maps for the four binary files and empty arrays for empty token or document files.

- `index.json`: version 1 manifest with `dictionary_id`, `layers`, `latents`, `tokenizer_hash`, `provenance`, SHA-256 file hashes, and `index_hash`.
- `table.npy`: structured `<f8` activation and `<i8` offset array of shape `(layers, features, 16)`.
- `counts.npy`: `<u8` positive-activation counts of shape `(layers, features)`.
- `tokens.bin`: flat `<u4` corpus token ID stream.
- `documents.bin`: fixed records with 128-byte UTF-8 document IDs, token start offsets, lengths, and truncation flags.

`tools/interp/build_index.py` builds or queries `FeatureIndex` folders up to the token limit `MAX_TOKENS`. The input comes from `--text-jsonl`, from `--local-dataset-manifest` or, by default, from a FineWeb stream (`tools/interp/text_stream.py`). The command checks `StopControl` in `sdk/python/caliper/interp/_memory.py`. The writer in `sdk/python/caliper/interp/_index_build.py` refuses an existing `index` folder. It writes to `index.tmp` and renames that folder to `index` after a successful build.

Without a disk index, `LiveFeatureIndex.labels()` scores the tokens that each feature promotes. The method `examples()` calls `Backend.top_examples()` if the cache lacks the result or the prompt history changes. The method `show()` returns promoted tokens and the most frequent tokens in the examples.

An online query requires `allow_online=True`, a `neuronpedia_id` and `CALIPER_AGENT_OFFLINE != "1"`. If the query fails or supplies no examples, `top_examples()` uses the local scan. The scan searches `recent_prompts` and `DEFAULT_CORPUS`, and returns a window of tokens around each example.

## Attribution Graphs and Patching

Circuit attribution requires a replacement model with transcoders. The check in `sdk/python/caliper/interp/_backend.py` precedes the call to `circuit_tracer.attribute()`. The file `sdk/python/caliper/interp/_graph.py` defines `Tracer` and `Graph`. The method `Backend.tokenize()` limits the token count of a prompt.

After attribution completes, the backend moves the graph to CPU, calls `_release_buffers()`, and runs `prune_graph()`. `sdk/python/caliper/_trace_defaults_gen.py` supplies the default pruning thresholds from the attribution trace command in `registry/commands.toml`.

`Tracer` keeps a 16-entry LRU cache keyed by prompt, active intervention signature, limits, thresholds, and label identity. `Graph.build()` allocates fixed-capacity device tensors at two tiers: `(NODE_CAP = 512, EDGE_CAP = 8192)` or `(LARGE_NODE_CAP = 8192, LARGE_EDGE_CAP = 262144)`. `Graph.publish()` atomically publishes `live:trace.counts`, `trace.node_i`, `trace.node_f`, `trace.edge_i`, `trace.edge_f`, `trace.label_text`, `trace.probs`, `trace.logit_tokens`, and `trace.logit_label_text`. `Graph.read()` serves bounded JSON pages (up to 256 nodes and 256 edges per page) from CPU lists with no GPU readbacks.

`validate_trace()` in `sdk/python/caliper/interp/_validate.py` verifies attribution faithfulness on the traced prompt and intervention state. It selects the most influential active features and sets each to zero in turn with `Backend.intervene_logits()`. For each clamp, it measures the demeaned target logit shift and inverts `output_logits_soft_cap` via `atanh` when active. The validator checks the sample count, the Spearman correlation and the number of correct signs.

`patch_sweep()` in `sdk/python/caliper/interp/_sweep.py` calls `Backend.patch_sweep()` to sweep `hook_resid_pre` across clean and corrupted prompts with equal token counts. Each batch contains `(layer, position)` cells. The sweep measures recovery of the logit difference between `positive_token` and `negative_token`. It publishes the normalized values in `live:patch.grid`.

## Wire RPC and Hosted Inference

Caliper Net uses the `interpret` operation in a `CONTROL` message. The file `sdk/python/caliper/_interpret_protocol.py` defines the version and the limits on payload size, string length and depth. The dispatcher in `sdk/python/caliper/_controls.py` sends `run.eval` to the evaluation service. It sends the `feature`, `trace` and `patch` commands to `InterpretationService` in `sdk/python/caliper/interp/_service.py`.

The service answers `trace.status` synchronously and queues up to 32 deferred requests. A full queue refuses a request with `interpret.busy`. While a trace waits or runs, the service refuses a second `trace.run` with the same code. `submit()` returns `queued` immediately on the network thread, and `step()` runs queued work on the model thread at the next checkpoint. Publication methods execute inside `_publication_scope()` watch leases so watch replacements abort stale writes with `interpret.watch_changed`. Any `CleanStop` latches failure across every queued reply.

The entry point `sdk/python/caliper/interp/_entry.py` starts `HostedInference` from `_hosted.py`.
`_hosted_resources.py` supplies `load_resources()` and `fixture_resources()`.
`HostedInference.start()` registers `HostedService` from `_hosted_service.py` before the weights load.
Thus viewers receive progress through `output.status` and `output.progress`.
The service exposes writable parameters (`prompt`, `selected_node`, `clamp`, `retrace`), read-only output parameters (`clamp.status`, `output.baseline`, `output.steered`), and actions (`run`, `generate`, `reset`, `apply_clamp`). It also registers `dallas.cell<n>` preset actions when `CALIPER_PRESET_MANIFEST` names a manifest file on a 26-layer transcoder with at least 16,384 latents.

Managed runs and hosted inference use `checkpoint_metadata()` in `sdk/python/caliper/_inference_checkpoint.py` to check the same JSON format.
The [product limits](../reference/limits.md) bound the size of the checkpoint and the number of values that the check visits.
At each step boundary, `HostedService` calls `update_output()` in `sdk/python/caliper/interp/_hosted.py`. A new run requests an initial trace unless it restores a checkpoint. Later requests depend on the prompt, interventions and the `retrace` control.

Run the [offline suite](testing.md#interpretability-suites) with the native modules and sidecar. The cases in `tests/commands/interp/test_native_capability.py` check capability negotiation. The case in `tests/commands/interp/test_command_sidecar.py` exercises the command host and Caliper MCP. Set `CALIPER_INTERPRET_HOST` and `CALIPER_MCP_EXE` to the built programs, because the case does not run without them.
