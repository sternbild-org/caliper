---
kind: procedure
---

# Model Interpretability

The `caliper.interp` subpackage in Caliper Py connects live tensor publication, attribution graphs, feature inspection, logit steering, and activation patches to `transformer-lens`, `circuit-tracer`, and `sae-lens`. Install the `caliper[interp]` extra as [Installation](../introduction/installation.md) describes, and read [Interpretability Layer](interpretability-layer.md) for the underlying architecture and tensor schemas.

## Backend and Dictionary Setup

If you import `caliper.interp` without `caliper[interp]` installed, Python raises `ModuleNotFoundError` and instructs you to install `caliper[interp]`.

Call `load_backend()` with any `transformer-lens` model name such as `"gpt2-small"` and a compatible sparse autoencoder (`sae-lens` release plus `sae_id`) or transcoder directory. Pass `model_ref="tiny-lm"` for offline testing without downloads:

```python
--8<-- "tests/commands/interp/test_dictionary_example.py:setup"
```

`backend.dictionary` returns a `DictionaryView` with uniform `metadata`, `encode(layer, x)`, and lazy `decoder_vectors(layer, ids)`. By default, `caliper.interp` selects `cuda` on Linux and other machines when CUDA is available. The backend defaults `TRANSFORMERLENS_ALLOW_MPS` to `1` and preserves an explicit value. For pretrained models it selects MPS if CUDA is unavailable and MPS is available. Otherwise it falls back to CPU if neither GPU is available. The offline fixture defaults to CPU.

`MemoryGuard` enforces [memory budgets](../development/platform-and-memory.md#interpretability-memory-budgets) for the index, traces and sweeps. The native device adapter reports whether the GPU and CPU share physical memory. On integrated CUDA devices, the guard reserves 20 percent of physical RAM for the OS and other host work. The rest covers process RSS and CUDA allocations together. The cgroup limit `memory.max` applies before this calculation.

## Feature Examples and Indexes

Use `LiveFeatureIndex(backend)` to inspect feature summaries and ranked 33-token activation windows in memory with zero disk setup:

<!-- fragment: Supply the backend with layer 8 and feature 42 from the dictionary. -->
```python
from caliper.interp import LiveFeatureIndex

index = LiveFeatureIndex(backend)
summary = index.show(layer=8, feature=42)
windows = index.examples(layer=8, feature=42, limit=8)
```

When a prebuilt disk index exists, resolve it from the dictionary folder with `FeatureIndex.resolve()` and open a read-only memory-mapped `FeatureIndex`:

<!-- fragment: Supply the backend and the path to its dictionary with a disk index. -->
```python
from caliper.interp import FeatureIndex

index_dir = FeatureIndex.resolve("/path/to/dictionary")
if index_dir is not None:
    index = FeatureIndex(
        index_dir,
        model=backend.model,
        tokenizer=backend.tokenizer,
        dictionary=backend.dictionary,
    )
```

Use `python -m tools.interp.build_index` to build a disk index inside `<dictionary>/index` from a JSONL corpus. Pass `--model <model> --dictionary <dir> --text-jsonl <corpus.jsonl> --device <cpu|mps|cuda>`. The tool defaults `--device` to `mps`. For either index, `feature.examples` publishes valid tokens from positions 4 through 28 of each ranked window, with indices from 0. The `token_strip@1` piece reads the `live:examples.*` tensors ([Example Panel Bindings](../agents/interpretation.md#example-panel-bindings)).

## Attribution Tracing

Circuit attribution requires a `ReplacementModel` with transcoders. Load a compatible backend and index before this example. The sparse autoencoder example above cannot supply that backend. Create a `Tracer` and call `.trace(prompt)` to prune and publish the circuit tensors under `live:trace.*`.

This page follows Anthropic's *Circuit Tracing* (Ameisen et al., 2025) and *On the Biology of a Large Language Model* (Lindsey et al., 2025). These examples use the Dallas prompt from the `circuit-tracer` tutorial (`demos/circuit_tracing_tutorial.ipynb`).

<!-- fragment: Supply a replacement model with transcoders and the corresponding index. -->
```python
from caliper.interp import Tracer

tracer = Tracer(
    backend.model,
    backend.tokenizer,
    backend.dictionary,
    backend=backend,
    index=index,
)
graph = tracer.trace("Fact: the capital of the state containing Dallas is")
caliper.step()
```

Prompts accept up to 32 tokens with BOS. By default, pruning uses `node_threshold=0.8` and `edge_threshold=0.98` from the attribution trace command in `registry/commands.toml`. Pass explicit `node_threshold` and `edge_threshold` values to request a different graph. Call `caliper.step()` once after a standalone trace. One-pass GPU programs and piece derive passes, such as `attribution_graph@1`, then read the published `live:trace.*` tensors.

## Clean Versus Steered Outputs

Call `configure()` before you install an intervention, because `configure()` ends prior interventions. Bind the backend to the active intervention service and call `Output.compare()` to publish baseline and steered top-10 next-token probabilities into `live:output.*` for `logit_bars@1`:

<!-- fragment: Supply a watched backend, and install an intervention after configure() for a steered comparison. -->
```python
from caliper._controls import CONTROLS
from caliper.interp._output import Output

interventions = CONTROLS.intervention_service
interventions.configure(dictionary=backend.dictionary, tokenizer=backend.tokenizer, backend=backend)
output = Output(backend, interventions)

comparison = output.compare("Fact: the capital of the state containing Dallas is")
continuation = output.generate("Fact: the capital of the state containing Dallas is")
```

`Output.compare()` evaluates clean row 0 against intervened row 1 without modifying permanent model weights. `Output.generate()` produces 24 greedy baseline tokens alongside 24 greedy steered tokens.

## Activation Patch Sweeps

Run `patch_sweep()` across all `(layer, position)` `hook_resid_pre` cells for two equal-length prompts (within the 32-token cap) to publish normalized recovery into `live:patch.grid` for `heat_grid@1`. This example uses the pair of Dallas and Oakland prompts from the same `circuit-tracer` tutorial:

<!-- fragment: Supply the backend and intervention service for both prompts. -->
```python
from caliper.interp import patch_sweep

pos_id = backend.tokenizer.encode(" Austin", add_special_tokens=False)[0]
neg_id = backend.tokenizer.encode(" Sacramento", add_special_tokens=False)[0]
result = patch_sweep(
    backend,
    interventions,
    clean_prompt="Fact: the capital of the state containing Dallas is",
    corrupted_prompt="Fact: the capital of the state containing Oakland is",
    metric={"positive_token": pos_id, "negative_token": neg_id},
)
```

The sweep batches up to 32 cells per forward pass and returns clean, corrupted, and per-cell recovery scores alongside the `live:patch.grid` binding. [Interpretability Calls](interpretability-calls.md) lists generated `caliper.interp` call signatures. [Interpretation Tools](../agents/interpretation.md) describes Caliper MCP usage, [MCP Commands](../reference/mcp-commands.md#feature-dictionary-commands) lists command schemas, and [Refusal Codes](../reference/refusal-codes.md) lists refusal codes.
