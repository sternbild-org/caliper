# GPU Programs

An agent that uses Caliper MCP (`caliper-mcp`) can write a WGSL program that runs on the GPU over a live tensor of a training script. The program draws new geometry in a scene panel or new pixels in an image panel. The script runs a program in its own process on the tensor in place, and the program never writes the tensor. A program runs only in a build of Caliper App that includes the WGSL compiler library, enabled from source with `CALIPER_WGSL_FROM_SOURCE=ON`. [Run Control and Events](run-control-and-events.md) describes the intervention tools that pair with this feature.

## Tools

Each command maps to one Caliper MCP tool with the first dot of its name replaced by `_`, such as `program_create`. The first three commands edit the open blueprint and produce a diff, one undo step, and a journal entry, as panel commands do.

[GPU Program Commands](../reference/mcp-commands.md#gpu-program-commands) lists the arguments, and [Tools](mcp-server.md#tools) says where to read the nested keys and the result. `program.create` adds a program, `program.patch` changes it and checks it again, and `program.remove` removes it. `program.status` reads the state of each program.

The app sends the programs of each instrument that a window shows to the script that it is attached to. It sends them again after each new attachment. Without an attached script, the state of a program is `waiting`. The [review rules](http-api.md#command-origin) for blueprint edits also apply to program edits.

## Program IDs in the Script

The app window and each browser window can show different instruments. The script then runs the programs of all of them.

Two instruments share one program when both conditions hold. The script would get the same message from both instruments. Nothing that the program computes from reads a control, a state or the selection. The title and the name of the panel do not count. A shared program takes one of the 16 places of the script.

An instrument can have a different program under an ID that is in use. For example, a person can duplicate an instrument and edit a program. The script then runs both.

The second one gets the ID of its blueprint, a hyphen and 12 hex digits, such as `rows-67746e663158` for the program `rows` of the instrument `two`. The digits come from these two IDs, thus the same pair always gets the same digits. A long ID loses its end, because an ID in the script has at most 55 characters. An ID stays with the first instrument that used it until the project closes, because the kept steps stay under it.

The ID of the blueprint is the one to use in each command and in each blueprint. `program.status`, the events and the texts in the panels also have it. The ID in the script shows in the Live page, in `catalog.list` and in the script itself. It also appears in the messages of a client that reads the stream. An edit that names it gets the ID of the blueprint in its place. The ID of another instrument is refused with `program.not_found`.

The path of a geometry output in a live scene follows the same rule. A different program that draws under a path already in use gets the blueprint path with a suffix. The suffix consists of a hyphen and 12 hex digits, as in `programs/rows-c9a18a6af8b2`. The digits come from the ID of its instrument and that path. A long path loses its end, because a segment has at most 63 characters.

A scene panel draws the entities of the script and of the programs of its own instrument. It does not draw an entity that only another instrument has. The options `include` and `exclude`, a pick and a selection use the path of the blueprint. The path in the script shows in the scene window and in the script itself. It also appears in the messages of a client that reads the stream.

## Linux CUDA Inputs

The [Linux wheel](../development/setup-and-build.md#linux-training-build) includes `caliper._producer`, which runs each WGSL pass as a CUDA kernel in the CUDA context of the script. The kernel reads a tensor of any PyTorch allocator at its own address. Thus a program needs no special allocation and no copy.

The producer compiles a kernel with NVRTC, the CUDA run-time compiler that PyTorch installs. If the environment does not have this library, the program gets `program.unavailable`. The message names the package to install.

The producer refuses an input with `program.import_refused` in these cases:

- The tensor is not contiguous.
- The tensor is not on a CUDA device, or the inputs of one pass are on different devices.
- The tensor is empty, or a program cannot read its element type.
- CUDA does not map all bytes of the tensor.
- The address of the tensor is not a multiple of 4.
- The tensor changed before the producer completed its read.

A remote install can stay in `waiting` until the next model step or paused pass, because the model thread creates the runtime. Before a pass, the producer waits for all CUDA work of the device. It skips a pass while PyTorch records a CUDA graph.

The kernels use a CUDA stream of the producer. The producer changes no stream, limit or allocation of PyTorch.

## Programs

A program has one compute pass with one dispatch. Its declaration holds the WGSL source, its inputs, one output and its limits.

The table lists the required keys and the optional keys specific to a compute pass. Inside a record, `?` after a key means that the key is optional.

<!-- BEGIN checked schemas one-pass -->
| Key | Type | Required | Meaning |
|---|---|---|---|
| `id` | `String (up to 55)` | Yes | The program ID. The limit counts characters. |
| `wgsl` | `String (1 to 65,536 characters), up to 65,536 bytes` | Yes | The WGSL source. The schema limits the character count and the wire format limits the byte count. |
| `entry` | `String` | No | The compute entry point. If you omit this key, the source must have only one compute entry point. Its name must differ from `main`. |
| `inputs` | `Array (up to 8) of {var, source}, source = live:<name>` | Yes | Each pair binds a variable to a live tensor. |
| `output` | `Object, kind = geometry, pixels, tensor` | Yes | The program writes one output of the selected kind. |
| `limits` | `{time_ms?, memory_mb?, every?}` | No | The limits on GPU time, memory and cadence. |
| `workgroups` | `Array (3) of Integer (1 to 65,535)` | No | The dispatch counts `[x, y, z]` for the compute pass. |
<!-- END checked schemas one-pass -->

An input names a tensor of the script. The name is a parameter name of `model.named_parameters()`, such as `0.weight`, or a buffer name of `model.named_buffers()`. A parameter name with `.grad` added is its gradient, and a module name with `.act` added is the last output of the module.

Script tensors published with `caliper._publish` also bind through `live:<name>`. Script-only tensors stay inside the script process and do not appear in `catalog_list` or `catalog_describe` until a `tensor` or `pixels` program publishes `live:program.<id>`. The program declares each input at `@group(0)` in order as `var<storage, read>`. An input that has no tensor yet keeps the state `waiting`, and a name that the script does not have gets `program.unknown_input`.

A geometry output draws as one entity of a scene panel. It has the keys `panel`, `entity` (`programs/<id>` when absent), `part` (`points` or `lines`), `max_count` (at most 1,000,000), `arrays` and an optional `style` with `colormap`, `vmin` and `vmax`. The program declares each array of `arrays` as `var<storage, read_write>`, and also a counter `count: atomic<u32>`. The runtime sets the counter to zero before each pass, and the first `count` items of each array are valid after it. The array `positions` is necessary, with three floats for each item. The arrays `colors` (one packed RGBA8 value for each item), `values` (one float for each item) and `radii` (points only) are optional.

A pixels output has the keys `width` and `height` (each at most 2048) and `format` (`rgba8unorm`). The program declares `pixels: array<u32>` with one packed RGBA8 value for each pixel in row order. The script publishes the image as the live view `program.<id>`, and an image panel shows it through a source whose catalog id is `live:program.<id>`. Because of this name, a program id has at most 55 characters.

A tensor output has `kind = "tensor"` and `shape` (1 to 4 dimensions and at most 1,000,000 elements over the wire). After its input bindings at `@group(0)`, the program declares `out: array<f32>` as `var<storage, read_write>` in row-major order. The script publishes that tensor into the app catalog as `live:program.<id>`. A blueprint `[[source]]` with `catalog = "live:program.<id>"` can keep `history` in `StepHistory` and run `[[source.transform]]` steps (`normalise`, `window`, `slice`). That source then feeds declarative panels or `sources.tensor(slot)` inside `ui.luau` ([Pieces](pieces.md#ui-pieces-and-live-interaction)).

A program can also declare one uniform buffer with the name `caliper`. The runtime fills this buffer before each pass. It supplies the step, the count of earlier passes, the output sizes, the seconds since the install and the cadence of the pass.

The `time_ms` limit requests GPU time for one pass. Without it, the program requests no specific time. The `memory_mb` limit covers the output buffers and the bound tensors in MiB. The `every` limit sets the fewest steps between passes. If you omit it, the runtime uses one step.

A dash indicates that the registry specifies no default.

<!-- BEGIN generated registry program-limits -->
| Limit | Registry Default | Maximum |
|---|---|---|
| `time_ms` | — | 50 |
| `memory_mb` | 64 | 512 |
| `every` | — | 10000 |
<!-- END generated registry program-limits -->

## Sandbox Rules

The sandbox is always on. The editor checks the source before an edit. After the binding checks, it translates the selected entry point for each device on every system. It checks MSL for Metal, SPIR-V for Vulkan and then CUDA. The first refusal gives `program.compile_failed` with the output name, the reason, the line and the column. If the writer gives no location, the editor points to the entry point name.

The script checks the program again before it runs. A failed program is an error of its panel and never of the app. It is also not an error of the training script, except after a [CUDA device fault](#cuda-device-faults). The script stops at the first failure in this order.

1. The ids, the counts, the sizes and the limits are inside their maximums.
2. The source is inside its size limit and has no `enable`, `requires` or `diagnostic` directive.
3. The compiler parses and validates the source. It refuses a store to a `var<storage, read>` binding.
4. A program has its compute entry point, with at most 256 invocations in a workgroup.
5. Each binding is declared, each input is a read-only storage buffer, and each output has its kind and its access.
6. The script imports each input in place on its device and never copies a training tensor. The import is read-only.
7. The output buffers and the bound tensors are inside `memory_mb`.
8. The frame validation of the graphics layer checks the bind groups and the dispatch.

A program has no file access, no network access and no access to a tensor that it does not declare. The runtime measures the GPU time of each pass.

A pass over `time_ms` does not stop a program. A browser also lets a page continue when work on a frame takes a long time. In that case, `requestAnimationFrame` calls the page at a lower rate.

A stated `time_ms` is the wish of the program for its GPU time in each pass interval of the cadence. The script uses `ceil(median / time_ms)` as a slowdown factor if the median of the last three passes exceeds `time_ms`. The declared interval and the maximum interval also limit the rate. The program needs three measured passes before this rule can change its rate.

For example, suppose N is 4 steps, `every` is 1 and `time_ms` is 4. A median of 9 ms gives a factor of 3 and a nominal interval of 12 steps. The estimated cost per cadence interval is 9 ms divided by 3, or 3 ms. The warning `program.slow_pass` appears if the factor reduces the rate below the rate from `every` and the cadence. Without `time_ms`, the cadence and the declared `every` still apply.

Caliper waits for each pass until the GPU ends it, with no clock of its own. Thus a long pass holds its training step. A hung device stalls the training's own GPU work in the same way, because PyTorch blocks on that work too.

The driver can end the command buffer of a pass with an error, such as a GPU fault. The pass then does not count as a run, and its outputs keep the results of the last run. The status reports `program.pass_failed` with the driver text. This text gives the error domain and code and the state of each encoder. The program runs again at its next pass.

When the error says that the process lost the Metal device (access revoked or device removed), every program stops on that runtime. The library then makes a new runtime and compiles the programs again at their next pass. Until then, each program waits with the error `program.device_lost` and the change `failed`. When no new runtime can be made, every program stops with `program.device_lost`.

### CUDA Device Faults

CUDA permits no more work in a process after a device fault. The bounds checks of each kernel prevent an access outside its buffers. Thus such a fault indicates an error in Caliper or in other code in the script.

If a fault occurs, every program stops with `program.device_lost`, and the library makes no new runtime. The script writes one line with the name of the program to its error output. The next CUDA call of PyTorch then raises an exception. Start the script again to run the programs.

A launch without sufficient device resources is not a fault. No kernel ran, thus the program gets `program.pass_failed` and runs again at its next pass.

## Errors

Each error has a code and one plain sentence. A message that comes from the compiler also has a line and a column in the source that the agent sent.

[GPU Programs](../reference/refusal-codes.md#gpu-programs) in Refusal Codes lists the codes.

If Caliper Py cannot load a native module that a program needs, the program reports `program.unavailable`.
The message names the module and gives the import error.
If the device lacks storage that the producer can import, the program reports `program.import_refused`.

Without the compiler library, `program.create` applies the edit with the warning `program.not_checked`, and no program runs. A host reports its codes in the status item and in a `program` event. The common codes are `program.unknown_input`, `program.import_refused`, `program.over_memory`, `program.layer_refused`, `program.over_budget`, `program.slow_pass`, `program.pass_failed`, `program.device_lost` and `program.unavailable`.

## Program Status

`program.status` reports each program of the open blueprint, and [Tools](mcp-server.md#tools) says where to read the keys of a report. A report says where the program runs and gives its state and cadence. It lists the time and memory of its passes and its last error or active warning. It also gives the SHA-256 of the source that the runtime executes. A training run has a measured share of the training time, and an interpretability run has none.

A program from a [foreign blueprint](pieces.md#foreign-blueprints) stays in `review` until `provenance.reviewed` contains its source hash. For a piece, the person selects **Approve piece** in Caliper App to record that hash. Agents cannot approve a piece through `provenance.approve`.

## Program Events

The tool `events_wait` takes the kind `program`. The event names the program and says what changed. The change `compiled` means that a host compiled the program. The change `warned` means that a program went over a budget such as `program.over_budget`, `program.slow_pass` or `program.draw_over_time` while it keeps running.

The change `failed` means that the GPU ended a pass of the program with an error, or that the device was lost. After an error of a pass, the program continues to run, and its status has the error `program.pass_failed` until its next good pass.

The change `refused` means that a check refused it, and the change `stopped` means that a host stopped it. The code of the event gives the reason. A refused submission does not increase the pass count or change the last completed step. An agent waits for the event instead of a fixed time.

## Cadence

A program can run at every step during capture or when the library sets the pace. It runs every N steps, and the script sets N by feedback from the time that the passes add to the wall clock. The aim is that the passes take at most 4 % of the training time. The rest of a 5 % loss stays for the hooks of `caliper.watch(model, optimizer)` and the publish path.

Capture and interpretability runs skip step marks. In other runs on Metal, the script records `torch.mps.Event` marks at each step in dense mode. Sparse mode marks pass steps and selected measurement steps. The record gives the queued work of torch to the GPU without a wait. The script reads with `query()` which marks completed, and it takes the completion times from these reads. A step without a pass never waits.

From the completion times, it measures two times for each cycle between two passes. The base step time `b` is the median of the last 9 cycles. The overhead `D` is the mean of the last 8 cycles without the largest and the smallest. It is the time that a pass adds to the wall clock. Control pauses, actions, and interpretation requests inside `caliper.step()` reset the open cycle and do not count as program overhead.

`D` is never less than the time that the script measures for the work of the pass itself. That time is the sum of two parts. The first is the time of the training thread in the view calls of the pass. The second is the CPU time of the sender thread for what the pass gave to it.

The sender time counts only for its origin, as in [QVM (Arnold, Vechev and Yahav, OOPSLA 2008, section 4)](https://doi.org/10.1145/1449764.1449776). Snapshots, series chunks and the outputs of the programs count. The work that the sender does without a pass does not count. That work covers numbers that the script adds to a series at each step, scene calls of the script, and audio. It also covers the messages of a viewer and a snapshot that the library publishes at once outside the passes.

In each cycle, `D` is the time of the first half less the time of as many steps of the second half. A loop can also do more work in some steps, for example at each second step. The two halves then hold different numbers of slow steps, and that difference is not a cost of the pass. N keeps the passes at the same place of such a pattern, thus the error has the same sign in each cycle. A mean does not remove this error.

Thus the script looks for the period of the pattern and removes the mean curve of the period from `b` and `D`. It uses phase dispersion minimization, the method of [R. F. Stellingwerf, *The Astrophysical Journal* 224, 953 (1978)](https://doi.org/10.1086/156444).

The search uses the last 500 steps of the second halves. It tries each period from 2 to 100 steps, because many training loops report the loss at each 100th step. The method loses accuracy with fewer than 5 steps for each phase, thus a period of 100 steps needs 500 steps. The significance test of the paper decides, with a probability of 1 %.

A simulated loop ran for 20,000 steps on a Mac and on a DGX Spark. Measurements showed that the search added 1.1 to 2.2 microseconds of processor time per step. A short run searches more often. In a run of the MNIST demo with 400 steps on a Mac, the search took 4.1 to 5.8 microseconds per step.

Two more rules are not from the paper. They are necessary because the passes depend on the result of the search:

- **Repeat between two passes:** A new period must also be significant in the steps between two passes alone. Without this rule, a simulated loop of equal steps that the GPU limits got periods of 17 to 58 steps. This occurred because the script sees the marks after a pass late.
- **Missing places of the pattern:** When N is near the period, the second halves can miss some steps of the pattern for a long time. The script then keeps the pattern that it knows. Without this rule, N rose to 170 for a time in a simulated loop. Each 32nd step was slow, and the correct value of N was 24.

The method has three limits. In each case, N can stay above the right value, thus the passes cost less than their share and the views update less often. The numbers are medians of simulated loops:

- **Slow steps at random places:** They have no period, thus their time stays in `D` when they fall in the first half of a cycle. When 2 % of the steps took 8 times as long, N was 2 times the right value.
- **A long period with short cycles:** The script finds a period only when half a cycle is longer than the period. When each 100th step took 10 times as long and the right N was 16, N was 6 times the right value. When the right N was 64 or more, N was at most 1.2 times the right value.
- **A period of more than 100 steps:** The script does not look for it. When each 120th step took 10 times as long and the right N was 64, N was 2.9 times the right value.

Then N follows from this rule:

<!-- fragment: Cadence update formula from the runtime, not a runnable command. -->
```text
N_want = ceil(D / (0.04 * b))
N_max  = max(3, min(10000, ceil(10 s / b)))
target = min(max(N_want, 3), N_max)
```

A run with a library pace can reset N directly to 1. Otherwise, each update can increase N by a factor of at most 2. When N exceeds the target by more than 25 percent, the script divides N by 1.5 and rounds down. The result stays at or above the target. The usual minimum is 3.

A new program runs at the first step boundary after its inputs and compiled program are ready. Later passes follow the measured cadence.

A paused checkpoint runs the programs of the shown instruments once at that step. Another instrument that a window shows can install programs during the pause. A viewer that subscribes to a tensor or pixel output receives the result from the paused step. Training resumes at its usual cadence.

At a pause, the producer runs each ready program once, including programs that a new instrument installs. Each snapshot carries the step number of that pause. A later pause gets fresh results even if the script uses the same step number again.

A viewer that subscribes during a pause receives the current tensor or pixel output. If the resource queue is full, the producer keeps the output in the program buffer and retries when space is available.

All programs share the pass steps, and one pass runs every due program. A declared `every` asks for a slower cadence and never for a faster one.

Two conditions together trigger a warning. `N_want` stays above `N_max` for 3 updates in a row, and the smallest declared `every` is also below `N_want`. Programs other than built-in library pieces then get a recoverable `program.over_budget` warning and keep running. Built-in library pieces get no hard stop and no `program.over_budget` warning.

Some loops already wait for the GPU at each step, for example with `loss.item()`. Such a loop gets a mark only every 8 steps, before a pass and at the pass.

The draw half of a piece in a viewer follows the same rule. A built-in library piece gets no time-based stop of its draw, and a late frame of it draws late. A workspace or inline piece gets the recoverable warning `program.draw_over_time` first. Only a frame of its draw that is not done after 30 s stops it with `program.draw_timeout`. A late frame that the driver ended stops every piece with `program.draw_timeout`. [Draw Budget and Removal](pieces.md#draw-budget-and-removal) gives the rules of the draw half.

The training-overhead cadence and `program.over_budget` do not apply to interpretability runs, where a step is not a training step. In an interpretability run, `step_ms` and `overhead_share` stay null, `last_cost_ms` measures only program work, and passes run without training-budget throttling.

`program.status` shows N, `D`, `b`, the share of the training time and the rate of passes.

With one geometry program under `caliper.watch(model, optimizer)`, a small model with steps of about 0.4 ms kept 95.9 % of its speed in a quiet run. A medium model with steps of about 11 ms kept 96.8 %. Loops that read the loss at each step kept 97.4 % and 98.7 %.

On the small model, the marks themselves cost about 1 % to 3 % of its short steps, thus its loss is larger than the measured share. On a loaded machine, the small model kept 93.6 % to 94.4 %. Each number is the median of five runs on one Apple machine with torch on MPS. Thus a model with steps below 1 ms can keep less than 95 % of its speed when the machine is busy.

## Views in the Cadence

The cadence of the programs also gates what viewers ask of the run. While the script calls `caliper.step()` and a viewer subscribes, snapshots, series chunks and scene colors run only on the pass steps. As a result, an attached instrument updates its panels a few times a second on a fast run. In the measurement, the panels updated 2.3 times a second when each step slept 10 ms, and 4.4 times a second at full speed.

Every value of a watched series, for example the loss, still arrives. The script gathers the value of each step on the device and moves the values in one chunk at each pass.

While views are attached, the passes keep to 2 % of the training time. GPU programs alone keep to 4 %. The script measures only its own part of a pass. The work of the viewer on the same snapshots costs the run about as much again.

Passes can come less often than every 0.5 s, for example with a costly program. In that case, the views can get a pass of their own every 0.5 s. They get it only while their own time in a pass is at most 2 % of 0.5 s, which is 10 ms. The cadence does not count such a pass, and the programs keep to N.

A script that calls the views by hand without `caliper.step()` keeps its ticks on the clock, at most 60 a second. A script whose checkpoints stop for a second does the same.

The step that ends in a hold of the run is also a pass of the views. That step is the last of the single steps, or the present step after a pause arrives. Each view that the script then calls takes one snapshot at any rate, and the held run shows its own step.

Each snapshot of a pass carries the cadence in the SNAPSHOT key `cadence` for a peer that announced `programs`. The keys are `every`, `passes_per_s`, `step_ms`, `pass_ms`, `share`, `budget`, and `limit`. See [Caliper Net 3.2](../reference/wire-protocol-3-2.md). The live catalog of the app gives a live view that the cadence thinned a warning when `limit` is `budget` or `floor`. The tool `catalog_list` shows it in the `warnings` of the entry. For example:

<!-- output: catalog_list warning text for a cadence-thinned stream. -->
```text
Updates every 19 steps, about 3.4 times a second, because the views and programs that viewers attach keep to 2 % of the training time, and one pass of them costs 8.13 ms against a step of 22.12 ms.
```

A full instrument attached through the app had live panels, kept steps, controls and an operator. With this instrument, a small model kept 95.8 % of its speed on a quiet machine. A medium model under the same instrument kept 99.6 %. Before the budget, the same instrument left the small model 55 % of its speed. Each number is the median of five runs on one Apple machine with torch on MPS.
