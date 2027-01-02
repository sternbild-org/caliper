---
kind: reference
figure: none
---

# View Calls

The view calls of Caliper Py send snapshots to eligible routes.

## Call Cost

The first call can open a session. Later calls check which routes can accept a snapshot. A network series can retain samples before a viewer connects. A static scene batch stages data without a viewer, and `caliper.audio()` with `CALIPER_AUDIO=1` stages host PCM and retains clips on active network routes. A scene call also runs argument checks on metadata and host values, and it copies tensors from non-host devices without queued copies to CPU. With no viewer of the scene attached, `scene.mesh`, `scene.lines` and `scene.points` cost a few microseconds ([Python Calls](../development/platform-and-memory.md#python-calls)).

## Rate Limit

Each view has a rate limit for each route. The `rate` argument of the call sets it.

<!-- by hand: The rate logic selects a policy for each route, whereas DEFAULT_RATE_HZ declares only the numeric default. -->
| `rate` | Meaning |
|---|---|
| `None` (default) | 60 snapshots per second (`DEFAULT_RATE_HZ`) for the session, the window, and the network route. Every call for `offscreen()` and `caliper.audio()`. `window(rate=...)` changes the window default |
| `> 0` | At most that many snapshots per second for this view |
| `0` | A snapshot on every call, when a slot is free |

The interval starts at the last snapshot of the view. A call inside the interval returns `False`. On the network route, the step that ends in a hold of the run is an exception. It takes one snapshot of each view at any rate, and a paused run shows its own step. A view other than a series has 3 slots. A slot is busy when the GPU has not finished an earlier snapshot or the viewer still reads it. If all slots are busy, the call takes no snapshot, returns `False` and does not restart the interval. For tensor views, the rate check raises `ValueError` for a negative or NaN `rate`. A tensor view call can return before this check when no viewer attaches. `caliper.audio()` checks `rate` on every call. It raises `TypeError` for `bool` and `ValueError` for negative, NaN, or infinite values.

A `series` is the exception. The local route buffers series values and uses `rate` to schedule snapshots, with one pending snapshot at a time. A flush can request a final snapshot before the interval ends. The network route uses its own publication rate. `watch(every=N)` drops N-1 of N hook calls before the rate limit applies.

[](){#caliper.show}
## `show`

::: caliper.show
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.points}
## `points`

::: caliper.points
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.series}
## `series`

::: caliper.series
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.histogram}
## `histogram`

::: caliper.histogram
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.audio}
## `audio`

Audio stays off by default. Set `CALIPER_AUDIO=1` in the environment to enable audio publication and wire capability negotiation. When audio is off, `caliper.audio` checks argument metadata and returns `False`. It performs no GPU synchronization, host copy, or route creation.

::: caliper.audio
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.watch}
## `watch`

::: caliper.watch
    options:
      show_root_heading: false
      show_root_toc_entry: false

::: caliper._watch.WatchHandle
    options:
      members: [remove, active, views, modules, groups]

With an optimizer, `watch` sets up checkpoints and disables automatic session creation. An existing server keeps its control permissions. It can publish `loss`, `lr` and the `model` scene. [Watch With an Optimizer](run-control-calls.md#watch-with-an-optimizer) describes it.

## MPS Zero-Copy

A snapshot is a few torch operations queued on the stream of the tensor. They write into a slot that the route allocated as CPU-readable shared memory and handed to torch through DLPack. The session uses a shared-memory segment, and the window uses a Caliper-made shared `MTLBuffer`.

The snapshot code calls no `.item()`, `.cpu()`, `.numpy()`, `.tolist()` and no `synchronize()`. It detects completion by polling a `torch.mps.Event` or a `torch.cuda.Event`. Neither `flush()` nor `close()` calls `synchronize()`, because both poll events. Caliper Py calls `synchronize()` only in exit cleanup, GPU programs, and interpretability helpers.

Caliper copies a CPU tensor into the slot once. If Caliper Py has no adapter for the device of a tensor, it first copies the tensor to the CPU.
For `points`, labels can be on the device of the points or on the CPU. Caliper refuses labels from a different accelerator.
