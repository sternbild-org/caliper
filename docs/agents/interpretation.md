# Interpretation Tools

Caliper MCP queries feature dictionaries, example windows, attribution graphs, activation sweeps, and hosted inference runs.
The model, transcoders, and sparse autoencoders stay inside the Python process.
Caliper App forwards bounded requests over the Caliper Net wire protocol and never blocks its render thread on model execution.

## Commands

Each command maps to one Caliper MCP tool whose name replaces the dot with an underscore, such as `trace_run` or `patch_sweep`.
Read commands use the `read` effect.
`trace.run`, `patch.sweep`, and `trace.validate` use the `run` effect and follow the run approval rules.

[Feature Dictionary Commands](../reference/mcp-commands.md#feature-dictionary-commands), [Attribution Trace Commands](../reference/mcp-commands.md#attribution-trace-commands) and [Activation Patch Commands](../reference/mcp-commands.md#activation-patch-commands) list the arguments.
[Tools](mcp-server.md#tools) says where to read the limits and the defaults.
The feature commands read the registered dictionary, the summary of one feature and its ranked example windows.

`trace.run` computes an attribution graph, `trace.status` reports its progress and the state of hosted inference, and `trace.read` reads the graph in pages.
The command table gives `trace.run` default thresholds of 0.8 for nodes and 0.98 for edges.
Set `node_threshold` and `edge_threshold` to change them.
`trace.validate` measures the zero-ablation effects of top features against the graph.
`patch.sweep` computes the recovery grid of two prompts and publishes it as `live:patch.grid`.

When a command needs review, it first returns an [approval ID](run-control-and-events.md#approval-events). Read the command response with `approval.result`.
After the operation starts, the response can say that the request is pending.
Call the same tool with only the `request_id` of that answer to poll the retained reply without a second operation.
A feature query names either a node row in the current graph or a layer and a feature.

## Run Service

A custom script can register `InterpretationService` before it starts its control loop. Pass `"tiny-lm"` for the built-in test backend, or pass a TransformerLens model name such as `"gpt2-small"` with a dictionary:

<!-- fragment: Supply the checkpoint loop that accepts requests for this service. -->
```python
from caliper.interp import LiveFeatureIndex, Tracer, load_backend
from caliper.interp._service import register_service, unregister_service

backend = load_backend("tiny-lm")
index = LiveFeatureIndex(backend)
tracer = Tracer(backend.model, backend.tokenizer, backend.dictionary, backend=backend, index=index)
service = register_service(
    model=backend.model,
    tokenizer=backend.tokenizer,
    dictionary=backend.dictionary,
    index=index,
    tracer=tracer,
)
try:
    run_loop()
finally:
    unregister_service(service)
    index.close()
```

`InterpretationService` queues at most 32 pending requests and executes them at `caliper.step()`.
`trace.status` returns cached state immediately without a model forward pass.
`feature.show` and `feature.examples` suspend interventions through the intervention service. Without that service, the query fails if the run controls have an active ablation hook.
Missing resources return structured error codes such as `interpret.missing_dictionary`, `interpret.missing_trace`, and `interpret.unsupported`.

## Example Panel Bindings

When a viewer picks a feature node in `attribution_graph@1`, set shared state `selected_node` and call `feature.examples` with `node`.
When `feature.examples` completes, the service publishes five tensors. Bind the inputs of `token_strip@1` to `live:examples.<input>`. For example, use `live:examples.tokens` for `tokens`. The title of each input gives its dimensions.

<!-- BEGIN generated registry inputs token_strip@1 -->
| Input | Type | Rank | Title and Dimensions |
|---|---|---|---|
| `tokens` | `i32` | 2 | Token IDs (16, 25) |
| `activations` | `f32` | 2 | Activations (16, 25) |
| `example_ids` | `i32` | 1 | Example IDs (16) |
| `valid_tokens` | `i32` | 1 | Valid Tokens Per Example (16) |
| `label_text` | `u32` | 2 | Packed UTF-8 Tokens (400, 16) |
<!-- END generated registry inputs token_strip@1 -->

The strip displays eight rows of 25 tokens per page across pages `0` and `1`.
Packed labels use 16 little-endian `uint32` words per token (at most 63 UTF-8 bytes plus a zero byte).
Set `activation_max` from `feature.show` (`max(1e-6, maximum)`).

`attribution_graph@1` binds `graph_counts` to `live:trace.counts` and binds `node_i`, `node_f`, `edge_i`, `edge_f`, and `label_text` to the matching `live:trace.*` sources.
For graphs with at most 512 nodes and 8,192 edges, `trace.label_text` has shape `(544, 16)`. Larger graphs use `(8224, 16)`.
Graphs above 512 nodes or 8,192 edges (up to 8,192 nodes and 262,144 edges) use shape `(8224, 16)`.

### Graph Density

`attribution_graph@1` fits token columns horizontally and layer bands vertically in an orthographic projection.
Nodes within each `(layer, position)` cell sort in descending influence order.
When the projected node radius falls below two physical pixels, the draw shader renders a single-pixel density marker. The marker preserves the node color and pick ID.
A closer zoom restores full node shapes once the radius reaches two pixels.

### Output Bars

In a hosted inference run, bind each input of `logit_bars@1` to `live:output.<input>`. For example, use `live:output.probs` for `probs`. The title of each input gives its dimensions.

<!-- BEGIN generated registry inputs logit_bars@1 -->
| Input | Type | Rank | Title and Dimensions |
|---|---|---|---|
| `probs` | `f32` | 2 | Baseline And Intervention Probabilities (2, 10) |
| `tokens` | `i32` | 1 | Shared Token IDs (10) |
| `label_text` | `u32` | 2 | Packed UTF-8 Tokens (10, 16) |
<!-- END generated registry inputs logit_bars@1 -->

Row `0` holds clean baseline probabilities and row `1` holds steered probabilities across a shared union of top tokens.
Standalone traces without `Output` also publish baseline-only `live:trace.probs`, `live:trace.logit_tokens`, and `live:trace.logit_label_text`.

## Inference Runs

The inference form of `run.start` launches a managed `HostedInference` process (`caliper.interp._hosted`) for a model, a dictionary and a prompt.
Hosted inference registers parameters `prompt`, `selected_node`, `clamp`, `retrace`, and read-only parameters `clamp.status`, `output.baseline`, `output.steered`, `output.progress`, and `output.status`.
It also registers actions `run`, `apply_clamp`, `reset`, and `generate`. When `CALIPER_PRESET_MANIFEST` names a manifest on a 26-layer transcoder with at least 16,384 latents, it also registers `dallas.cell<n>` preset actions.

`run.fork` refuses with `run.fork_unavailable` for inference runs too.
`trace.status` includes an `inference` dictionary with `prompt_hash`, `interventions_hash`, latest `comparison` top tokens, and `generation` token counts.

## Text Parameters

`caliper.param("prompt", "")` registers a free-text parameter under the `text_params` wire capability.
Values accept up to 4,096 UTF-8 bytes without embedded NUL characters.
The Caliper App run bar edits `param:prompt` directly, while `ui.luau` updates it through `cmd.run("run.set_param", ...)` from a `ui.input_text` control.
Read-only `ui.text_mono` widgets or bound-text `primitive = "text"` panels display `param:output.baseline`, `param:output.steered`, and `param:output.status`.
When you press Return or leave the prompt field, the app retraces the graph at the next run boundary. At that boundary, it also updates output bars, regenerates continuations and refreshes examples.

## Structured Wire Metadata

Interpretation requests travel over the Caliper Net wire protocol CONTROL and CONTROL_REPLY frames when both peers announce `interpretation`.
Requests use `op = "interpret"` with `{"version": 1, "method": ..., "params": ...}`, and replies return `queued`, `ok`, or `error` with structured JSON payloads.
Each structured payload has a 256 KiB byte limit, at most eight nesting levels, 64 keys per object, 512 items per list, and 16,384 total values.
