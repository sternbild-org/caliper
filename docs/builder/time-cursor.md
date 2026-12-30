# Time Cursor

The time cursor moves over the recent steps that Caliper keeps. Every panel that reads kept steps shows the value at the cursor. The cursor changes only the view, and the run goes on.

## Step History

Caliper App keeps the recent values of a source in its own memory. The script keeps nothing for it. The key `history` of a source sets how many steps the app keeps.

While a run is attached, Caliper also retains snapshots of live views that no instrument uses yet.
Each view retains up to 64 steps by default, within the same memory budget as source history.
An evaluation view (`live:eval.*`) retains only its newest snapshot.
An active source can request more steps through `history`.
When an instrument opens, its source receives the retained snapshots with its transforms and depth limit.
An evaluation source (`live:eval.*`) with no `history` or `history = 0` keeps no steps and always shows its newest reply.
Each instrument recovers the rings of its evaluation sources with positive `history` after another instrument opens. A removal of the instrument ends these rings.
Other sources rebuild from raw snapshots and include the steps kept while the instrument was closed.
This keeps evaluations with different batch shapes separate without making training history stale.
An ended run retains this history until detachment or a workspace change.

The Stable Diffusion capture retains source snapshots and GPU resources for all 51 evaluations.
Model 3D and Word Attribution can select each evaluation after the capture ends.
Fine-Tune retains samples at its configured interval and selects the nearest sample for each run.

```toml
[[source]]
id = "act"
catalog = "live:blocks.0.attn.proj.act"
history = 2048
transform = [
  { op = "slice", axis = 0, start = 0, stop = 64 },
  { op = "reduce", fn = "norm", axis = 1 },
]
```

The app keeps the value after the longest run of steps from the start that read no reference. A source without references thus keeps its final value. It keeps one value for each step, and a later value of a step replaces an earlier one. The step comes from the stamp of the snapshot.

The network transport retains stamped snapshots and published resources before the next display frame.
Point history keeps older values when a source changes shape. A window uses only the newest contiguous run with one shape.
Thus arrivals between frames remain available within the history limits.

While the script calls `caliper.step()` in Caliper Py, a live source updates only on the pass steps of the shared cadence. Under that cadence, the source updates a few times a second on a fast run. The gaps between kept steps are thus as wide as the steps between two passes. A watched series still delivers every value. See [Views in the Cadence](../agents/gpu-programs.md#views-in-the-cadence).

<!-- BEGIN generated schemas history -->
| Limit | Value |
|---|---|
| Source history | 0 to 65,536 steps |
| Default live depth | 64 steps |
| All runs | 2 percent of physical RAM, at least 768 MiB |
| Budget override | CALIPER_HISTORY_BUDGET |
| One source | 128 MiB |
| All published resources | 512 MiB |
| Programs per blueprint | 16 |
| Resources per program | 8 |
| Resources per run | 128 |
| One buffer version | 128 MiB |
| One texture version | 256 MiB |
<!-- END generated schemas history -->

The default live depth applies to a live tensor source without `from` that uses the standard history path.
An on-demand evaluation or a source that starts with a script operator has no history by default.
A chain with a `window` reads kept steps and keeps none of its own.
Other sources have no default history.

At the minimum total budget, the resource limit leaves at least 256 MiB for sources.
See [Resources and Step History](../agents/pieces.md#resources-and-step-history) for the rules for published versions.
Each managed run has separate history.
A new blueprint or changed chain reads retained live snapshots to fill its source history.

When a finished demo instrument reopens, Caliper restores its run history and published resources.
Inactive instrument rings share the same source budget. When the data exceeds it, these rings leave before an inactive run does, the oldest rings first.
Inactive runs share the same total budget and resource limit with the active run.
When that data exceeds either limit, Caliper evicts the oldest inactive run.
Caliper retains at most 16 inactive runs.

When the requested steps need more than the budget, the app shortens the largest rings first. `cursor.get` gives the depth that each source keeps. A source that keeps fewer steps than requested has a `note`. It names the source and the limits and suggests a reduce step before the kept value. `history` on a source whose root is not a live tensor is `blueprint.history_not_allowed`, and a value outside the range is `blueprint.out_of_range`.

Over `caliper.serve()`, each value of a live series carries the step at which the script logged it. A source over a live series that states `history` keeps each value at its own step. For an unstamped series, that source keeps the newest value at the arrival step. A window over that source then gives the values with their steps. A series without `history` keeps nothing in step history, and the series panel draws its ring as before.

## Series History

A chart over a stamped series shows the recorded scalar values from step 0 (the first step of the run). This holds when its instrument opens at the start of the run, during training, or after the run ends. The live view of a series holds its newest 65,536 values with their steps, and `history` is at most 65,536 steps. In each frame, Caliper gives each source over the series every value of the run that the view holds, at its step. A source that opens late thus receives the full series from step 0, and new values follow. The same applies when a source grows its `history`.

A step identifies a sample within a run. A late sample can fill a gap or replace a value at the same step. It does not remove later steps from this source or any other source. Caliper trims the history of each source to its depth after each group of samples.

The sender identifies the run. The history changes when the owner selects another run or replaces the attachment. A script that starts a new run must give it a new identity. A smaller step on the same attachment cannot state the end of a run.

Behind a stream link, the session names the run. Thus two sessions of one hub have two histories, and so have two scripts that serve the same address one after the other. A connection that comes back to its session continues the history of that session.

The catalog entry of the series (`catalog.describe`) gives the reason when step history lacks values.

- Some values in a stamped series have no step stamp. Caliper cannot place them in step history. It keeps each stamped value at its recorded step. The warning stays until all values in the view have stamps.
- The first values of the run left the view before Caliper read them. This occurs when Caliper attaches after the sender dropped them, or after more than 65,536 values. The history then begins at the oldest value that the view holds.
- The history budget gives the source fewer steps than the series has. The source keeps the newest steps.

Gaps between step numbers alone cause no warning. For example, a series with six values at steps 0, 10, 20, 30, 60 and 70 has a stamp for each value.

An unstamped series has no recorded steps. Caliper keeps its newest value at the step of the run at each arrival, and its catalog entry says so. An instrument that the workspace does not hold, opened after the run detaches, reads the newest steps that Caliper kept for the series. That is 64 steps, or the largest `history` that an instrument of the workspace states for the series.

## Window Step

The step `window` stacks the kept steps of another source. It is the first step of a source and reads the kept steps of the source that `from` names. That source must keep all of its steps, or the validator gives `blueprint.no_history`.

<!-- BEGIN checked schemas fields transform_window -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `op` | `window` | Yes | Set this key to `window`. |
| `start` | `Integer (-9,007,199,254,740,991 to 9,007,199,254,740,991) or reference` | No | The first step to include. |
| `stop` | `Integer (-9,007,199,254,740,991 to 9,007,199,254,740,991) or reference` | No | The last step to include. |
| `steps` | `Integer (1 to 65,536) or reference` | No | The last N kept steps up to the cursor |
| `x` | `extension` | No | Extensions |
<!-- END checked schemas fields transform_window -->

`steps` excludes `start` and `stop`, and a window with both is `blueprint.bad_transform`. When `start`, `stop` and `steps` are absent, the window holds every kept step. A window never holds a step after the cursor. While the cursor follows the run, a window ends at the newest step that its source shows. Before the source has its first data, the window waits with it.

A window over a tensor source gives a tensor with shape (W, ...) in step order. A window binds as the columns `step` and `value`, such as `x = "loss_window.step"`.

## Cursor

The cursor is the built-in state `cursor`. A reference reads its fields. Only the transport, the cursor commands and new steps change them.

The command schema `cursor_state` defines the response fields.

<!-- BEGIN generated schemas cursor -->
| Field | Type | Required | Command Description |
|---|---|---|---|
| `step` | `integer` | Yes | The step that the panels show. |
| `first` | `integer` | Yes | The first step that a source keeps. |
| `latest` | `integer` | Yes | The newest step that a source keeps. |
| `live` | `boolean` | Yes | Whether the cursor follows the newest step. |
| `playing` | `boolean` | Yes | Whether the cursor plays forward. |
| `speed` | `number` | Yes | The play speed in steps per second. |
<!-- END generated schemas cursor -->

The app uses the first step the cursor can show. A source can keep an earlier step outside this range.
The command description of `latest` refers to a kept step. The two descriptions differ when the app receives a step that no source keeps.

<!-- by hand: The command schema describes source history. The app uses the first usable step and the latest received step. -->
| Field | Meaning in the App |
|---|---|
| `first` | The first step that the cursor can hold |
| `latest` | The newest step that the app received |

The command `cursor.set` accepts a speed from 0.1 to 1,000 steps per second.

The cursor starts live, and it moves to each new step. During playback it moves through the available range. When windows show different instruments, the play starts at the earliest step that one of them shows. An instrument whose steps start later shows its first one until the play comes to it. It becomes live at the newest step.

A held cursor stays at its step. Step back and step forward move between available steps. A request outside the range goes to the nearest available step. The result gives the applied step.

All instruments share one cursor, and each instrument reads it within the steps that it keeps. If an instrument does not keep the held step, it shows its first available step. If a required source has no sample, the instrument shows the newest step. Neither case moves the cursor for the other instruments. Thus the held step returns when the first instrument opens again. Step back and step forward start at the step that the window shows.

The range starts at the first cursor step that the retained bindings in each `ui` panel with a fixed required window can serve. The window needs a retained sample at or before that step. A direct binding without a retained sample can use a live value without a step stamp. The current source choices and window bounds apply to the range. Static inputs and on-demand replies use their own availability rules.

Only fixed window bounds set the start. When all windows use cursor-dependent bounds or the panels use no windows, the cursor uses the union of kept steps.

## Latest at the Cursor

Each panel shows, for each timed source, the newest kept value at or before the cursor. A source with `from` evaluates its own steps on that value. If the source has no kept value at the cursor, Caliper checks the raw snapshots of the run. A live value without a step stamp can serve any step. If a timed source has its first publication after the cursor, the panel reports that source as unavailable.

An evaluation source (`live:eval.*`) with no `history` or `history = 0` keeps no steps and shows its newest reply at any cursor step. It contributes no step to the source gate and sets `live_only` in its data at a held cursor. While a new live evaluation runs, a panel holds its previous complete frame without blanking, as in Stroke Evidence. In `sdk/python/caliper/_watch_eval.py`, cached `run.eval` replies preserve the step at which the model evaluated the input. Thus a later subscriber or a held cursor receives the true evaluated step rather than a later live step. A UI piece can request a new evaluation when its result is absent at that step.

The transport in Caliper App sends `cursor.set` and `cursor.step` to the session queue. A browser window that shows another instrument sends them with the ID of its instrument, and they then use the kept steps of that instrument. Each command takes effect at the next drain. The session advances playback once before the app draws the frame. A request for `page.snapshot` does not advance playback. Playback stops while no window shows an instrument, and it continues while the app window or a browser window shows one.

The browser session shows the same cursor as Caliper App. The session applies cursor commands from both windows in queue order. A viewer link keeps a private cursor and sends its step with `page.snapshot`. That request does not move the session cursor.

<!-- by hand: No declaration gives the display behavior of each panel at the cursor. -->
| Panel | At the Cursor |
|---|---|
| `series` | The points up to the cursor, and a vertical line at the cursor when it is not live |
| `heatmap`, `image`, `histogram`, `points`, `table` | The value of each source at the cursor |
| `text` | Each field at the cursor |
| `scene` | Each entity at the cursor. A live scene from the script stays live, and the header keeps its `live:<name>` label. |

`panel.data` states the step that a panel shows in `data.cursor`, with the keys `step`, `live_only` and `window`. A panel that reads one value has the step. A panel that reads a window has the window and no step.

## Transport Control

The control kind `transport` binds `cursor`. It shows, from left to right, a step back, Play or Hold, a step forward, Live, a speed menu and the step as text. The speed menu shows only when the cursor is placed, in a hold or in a replay. While the view follows the live run, the control reserves its place and draws no menu. The text reads "No kept steps yet", "Live &lt;step&gt;", "Playing &lt;step&gt; / &lt;latest&gt;" during playback, or "Held &lt;step&gt; / &lt;latest&gt;" in a hold.

The option `speed` sets the speed at open, with a default of 10. With `keys = true`, the default, Space plays or holds, the arrow keys step, Home goes to the first kept step and End goes live.

## Run Pause and Cursor

The pause of the run and the cursor are two things. A pause stops the script at a step boundary. The cursor chooses which kept step the panels show. A hold never pauses the run, and a pause never moves the cursor. The run has its own button, a control bound to `run:pause`. While the run is paused, the transport shows the chip "Run Paused".

## Cursor Events

A step or a change between live, play and hold adds a `cursor` event. A speed change alone sends no event. [Events](../agents/run-control-and-events.md#events) lists its keys.

A move by a command, a step or a key adds the change `moved`. When a held cursor leaves the kept steps of every source, it moves to the first kept step and adds the change `clamped`. A move by play or by a new live step adds no event, because such moves would push the decisions out of the event history. [Scene and State Tools](../agents/scene-and-state-tools.md#cursor-commands) lists the commands.
