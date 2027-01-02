# Data Flow and Threads

This page describes the processes of Caliper, its three runtime pipelines and the rules of thread ownership. Each pipeline separates GPU rendering and UI interaction from slow I/O and model compute. Explicit thread ownership rules and narrow locks prevent frame stalls and Python GIL contention. [System Architecture](system-architecture.md) gives the layers and the target command path.

## Processes

```mermaid
flowchart TB
    subgraph desktop["Caliper App Process"]
        host["Caliper App (src/app/application/, src/runtime/)"]
        embed["Caliper C++ View Part (sdk/c/include/caliper/, src/runtime/embed/)"]
        builder["Headless Builder (src/core/)"]
        runner["ModelRunner (src/core/runner/)"]
        host --> embed
        host --> builder
        host --> runner
    end

    subgraph agents["Agent Processes"]
        mcp["Caliper MCP (caliper-mcp stdio)"]
        acp["Caliper AI (caliper-agent) or ACP Agent"]
    end

    subgraph pyproc["Python Run Process"]
        py["Caliper Py and Interpretability (sdk/python/caliper/)"]
        prod["Producer GPU Runtime (src/compute/producer/)"]
        py --> prod
    end

    subgraph instproc["Instrument Host Process"]
        insthost["caliper-instrument-host (src/runtime/instrument_process/)"]
    end

    subgraph browser["Browser Process"]
        web["Caliper JS and WebAssembly (sdk/js/, web/wasm/)"]
    end

    acp -->|"ACP v1 stdio"| host
    mcp -->|"Caliper API /v0"| host
    acp -->|"Caliper API /v0"| host
    host <-->|"Unix Socket, Shared Surface, Arrow IPC"| insthost
    runner -->|"Child Process Contract"| py
    py -->|"Caliper Net wire protocol 3.2 or Shared Memory"| host
    host -->|"Caliper Net wire protocol 3.2 and /v0/blueprint"| web
```

Caliper separates host UI rendering, agent work, model computation, and untrusted file loaders into distinct OS processes. Process isolation keeps the app free of model weights, tokenizers, sparse dictionaries, and Python interpreter locks.

<!-- by hand: CMakeLists.txt, src/runtime/instrument_process/services.cmake and src/agent/mcp/CMakeLists.txt set native names in add_executable() calls. pyproject.toml declares caliper-agent. -->
| Process | Launcher or Owner | Transport | State Held |
|---|---|---|---|
| `caliper` | User or Caliper CLI starts Caliper App | Window UI, Caliper API on `127.0.0.1`, wire protocol hub | Window, renderer, DuckDB stores, session, live view caches |
| `caliper-instrument-host` | `InstrumentLoader` (`src/runtime/instrument_process/`) | Unix socket, shared surface, Arrow IPC channel | One C++ library instrument, UI contexts, jobs, and GPU device |
| `caliper-mcp` | External agent or side chat starts Caliper MCP | Model Context Protocol JSON-RPC on stdio, loopback HTTP `/v0/commands` | Tool definitions, bearer token, stateless request relay |
| `caliper-agent` | `AcpClient` inside `caliper` starts Caliper AI or an external ACP agent | ACP v1 JSON-RPC on stdio, loopback HTTP `/v0/commands` | Conversation state, model provider client, scoped tool session |

For a training run, `ModelRunner` uses a local WebSocket on `127.0.0.1` with wire protocol 3.2 and `CALIPER_RUN_*` variables. The child holds the PyTorch model, optimizer, checkpoints and `caliper_producer` GPU state. For inference, `caliper.interp._entry` uses wire protocol 3.2 over WebSocket with `interpretation` and `text_params`. The child holds the TransformerLens model, tokenizer, sparse dictionary, index and tracer.

The Python loader in `src/core/loaders/python_loader.cpp` passes subprocess arguments and temporary Arrow or tensor files to a worker. The worker runs the workspace loader script through `sdk/python/caliper/loader_host.py`.

Caliper JS runs in the default browser or Jupyter. It uses HTTP `/v0/blueprint`, `page.snapshot` and WebSocket `/v3/stream`. The instrument page uses WebGPU, and stream views use WebGPU or Canvas 2D.

On macOS and on Linux with Vulkan, `src/runtime/instrument_process/` runs each C++ library instrument in a separate `caliper-instrument-host` process. Each child loads one library and owns its UI contexts, jobs, and GPU device. On macOS, the child uses Metal and shares frames with the app through `IOSurface`. On Linux, it uses Vulkan and shares frames as Vulkan memory descriptors over the Unix socket. Caliper App owns the metrics, artifact, data, and feed stores and serves them over `caliper_process_services`. A parent watcher exits the child if the app terminates.

`ModelRunner` in `src/core/runner/` manages child run lifetimes for both training scripts (`kind = "script"`) and hosted inference runs (`kind = "inference"`). For a training run, `ModelRunner` launches the workspace Python interpreter on the verified workspace script path. For an inference run, `ModelRunner` runs the module `caliper.interp._entry` with `python -E -P -u -m`. That entry point calls `sdk/python/caliper/interp/_hosted.py` and loads the requested model and sparse dictionary inside the child process. Every managed child receives `CALIPER_RUN_ID`, `CALIPER_RUN_DIR`, `CALIPER_RUN_LINK_FILE`, `CALIPER_RUN_APP_PID`, and optional parameter, prompt, resume, or intervention variables. Output writes to `<run dir>/output.log` and rotates to `output.log.1` at 8 MiB.

No managed child outlives the app. On POSIX, `child_process_posix.cpp` spawns each child in its own process group, and `sdk/python/caliper/_managed.py` runs a parent-watch thread that exits when `CALIPER_RUN_APP_PID` disappears. On Windows, `child_process_win.cpp` assigns each child to a job object that terminates the tree when the app closes. `run.fork` refuses with `run.fork_unavailable`, but both runners keep their fork paths. Training forks restore `.pt` model and optimizer states. Inference forks restore `.json` metadata checkpoints with equal resource bindings, prompt text, feature selection, and active interventions.

Agent processes stay isolated from both the app UI and the Python model. Caliper MCP (`caliper-mcp`) runs as a thin stdio server that forwards tool calls to loopback `ApiServer`. An outside agent uses the `mcp` token, and the side chat gives its agent a token with the origin `agent`. External ACP chat agents and Caliper AI (`caliper-agent`) speak ACP v1 over stdio to `AcpClient`. External ACP chat agents use their own logins, thus Caliper handles no keys for them. Caliper AI reads provider keys from the OS credential store through child environment variables only. The [mode](../agents/side-chat.md#modes) of the agent and your saved rules decide which of its commands wait for your approval in the app.

## Live View, Scene, and Piece Pipeline

Live instrumentation starts in the user's Python script when it calls `caliper.show()`, `caliper.watch()`, `caliper.scene()`, or `caliper.step()`. `sdk/python/caliper/_adapter.py` (`TorchAdapter` and `StepMarks`) implements the PyTorch boundary. It exports contiguous tensors through DLPack without copies and installs forward and gradient hooks. On MPS, it records `torch.mps.Event` marks so the runtime measures step latency without a stall on the training queue.

When a viewer installs a GPU program or piece derive half, `sdk/python/caliper/_programs.py` loads `caliper._producer` (`sdk/python/src/_producer.mm` or `_producer.cpp` over `src/compute/producer/`) on demand. At each due step under the adaptive cadence, the producer runtime waits on the step mark and runs WGSL passes on its own queue. The graphics backend waits for completion before the producer publishes the output. On Linux, the queue is a CUDA stream of the producer, and each pass is a CUDA kernel. A retained output keeps its allocation until the last capsule releases it. Three checks keep model tensors read-only: Naga WGSL validation, binder reflection checks, and read-only `ExternalBuffer` imports in `caliper_gfx`.

Snapshots, series chunks, scene updates, and piece resources leave Python over one of two transports. On the local shared-memory route, `sdk/python/caliper/_ring.py` (`SnapshotRing`) writes tensor data into shared-memory slots mapped by `caliper._live`. On the network route, `sdk/python/caliper/_net_ring.py` (`NetRing`) stages asynchronous copies into pinned host memory. The `caliper.net` pump thread polls GPU completion events and hands finished payloads to `sdk/python/src/_netio.cpp`. That native sender encodes and transmits the Caliper Net wire protocol (version 3.2) frames over loopback WebSockets on a C++ thread that never acquires the Python GIL.

On the viewer side, frames travel either directly from the producer or through `Hub` in `src/protocol/net/` (`hub.cpp`, `hub_flow.cpp`, `hub_scene.cpp`). The hub shares snapshot payloads across viewers without per-viewer copies and enforces latest-wins flow control per subscription. It keeps scene resource bundles intact before it drains other frames. Inside the app, `NetSource` (`src/runtime/live/live_net_source.h`) copies wire payloads into a four-slot ring of shared-storage Metal buffers, while `ShmSource` (`src/compute/live/live_run.cpp`) reads shared-memory slots directly.

Each source supplies a `Snapshot` with an `ExternalMemory` description and the tensor device. The viewer passes the payload and label offsets separately because both regions share the same allocation. The CPU address gives the catalog and audio views access to the same bytes. The source keeps the slot until the viewer releases its claim.

On the frame thread, `SceneView` (`src/runtime/live/live_scene.h`) updates `SceneTree`, and `ScenePieces` (`src/runtime/draw/scene_pieces.h`) maps scene batches and overrides to library pieces. `DrawRuntime` (`src/runtime/draw/draw_runtime.h`) then composes and submits WGSL passes, and `caliper_gfx::Backend` (`src/compute/gfx/gfx.h`) renders Metal pixels. Caliper JS decodes the same wire protocol (version 3.2) stream in `web/wasm/` (`caliper_wire`, `caliper_view_layer`) for WebGPU or in `sdk/js/protocol/` for Canvas 2D views.

## Demo Workspace Preparation

A host job prepares the files of a built-in demo. The worker reads the bundle, waits for the workspace lock and updates the files.
The frame thread shows the usual progress message and checks the result once per frame.
Only a complete bundle and a valid launch configuration let the frame start the workspace change.
The progress message stays on the screen while the old session closes and until the frame switches to the demo workspace.
If the job fails, Activity shows the reason and the current session stays open.

The old session stays open during the job, thus the open instrument can change.
If it then has a change that the person did not answer for, the frame asks the save question again before the close.
The progress message is not on the screen while a save question is open.
Cancel keeps the open workspace and drops the prepared result.

A second start of the same demo shares the first job and opens the demo once.
The frame uses the instrument, stream and script option from the last request.
Cancel or quit interrupts a lock wait. The worker finishes an update that already started because the digest list must agree with the files.
The app discards the result on quit or when a different project replaces the request.

## Command and Blueprint Pipeline

Interactive edits, queries, and automation flow through one typed command pipeline regardless of origin. These clients submit commands: external agents through Caliper MCP (`caliper-mcp`), Caliper AI (`caliper-agent`), user-installed ACP agents in `SideChat`, direct gestures in `BuilderPane` (`src/app/builder/builder_pane.h`), the browser session page, and programs that call Caliper API. Remote and sidecar clients send Caliper API `POST /v0/commands/{name}` requests to `ApiServer` (`src/app/api/api_server.h`) over loopback `127.0.0.1`. `ApiServer` binds each bearer token to a fixed origin (`api`, `mcp`, `agent`, `ui`, or `viewer`). A client-supplied origin header never changes that origin. It also validates `Host` and `Origin` headers, enforces a 1 MiB body cap, and returns an approval ID for each command that needs review.

Caliper API, interface controls and scripts submit commands to `CommandQueue` (`src/core/commands/queue.h`).
Only the frame thread drains the queue because it owns the renderer and the session.
A headless session uses one thread for the same work.
The queue checks the thread before it removes an item.
It processes commands, approval decisions and job replies in order.
A caller can wait for a reply if another thread drains the queue.
A headless client with a separate drain thread waits for each reply in the context bundle.
The window reads the replies in later frames.
The frame can make an immediate call if the command needs no readback.
Such a call takes the next turn and leaves the waiting work of the other clients to the drain, because two clients have no common order.
Thus a command of an agent cannot stop an edit of the person.
The edits of the person keep their order: while an earlier workspace change from the window waits, an immediate one gets `command.busy`.
Other calls on the frame must submit the command and return to the renderer.

The drain gives handlers and reply functions a token that identifies its turn.
After each change, the drain gives the state writer one snapshot of the document, previews and history.
The writer can replace a pending snapshot with a newer one because each snapshot holds the full state.
The writer can release a snapshot after it writes the data.
The drain creates new history stacks for each edit and copies the records of each step that changes.
An earlier reader can release the last shared reference before the edit. The reference count alone cannot order the read and the edit.
Each document or preview edit creates a new version. The drain applies the preview edits to the new document before it releases the document lock.
If an edit no longer applies, the preview reports a conflict. An undo can restore its base.
The preview reader and the panel resolver take both versions under the same lock. They can then read the data on another thread.
A read updates only the time of last use. The drain removes expired previews.
The close of a session is a queue item, the command `session.close`, thus it has one position in the queue order.
Caliper App requests a normal end for a workspace change and a shutdown for quit.
If the workspace job waits for the file lock, the close interrupts that wait.
After the worker commits to cleanup of staged files, it must finish because it can delete files.
If the open succeeds, the frame thread submits the command when it adopts the session.
The drain then closes admission and withdraws each job that still waits for the worker.
After that it requests the end of each open command job, thus the worker starts no job that the close ends.
A job that no worker took ends in that turn, and a job on a worker ends with its reply in a later turn.
A job past its commit point keeps its worker legs, because the drain does no file access.
The drain that finds no open job joins the idle worker, answers `command.shutdown` to each item that waited and adds the `session` event.
The event seals the ring and releases each reader that waits. The queue is shut down when that drain is done.
This order has a reason: a thread that finds the queue shut down can release the session, thus the readers must have the end before that.
The app draws frames until the queue is shut down, then it releases the workspace.
The next workspace opens its files only after the previous session releases its lock.
A thread outside the session sequence submits the close and waits for the owner.
[Owners and Ends](owners-and-ends.md) lists each owner and its end statement.

The command table marks `capture.frame` as a barrier.
The drain stops at the barrier because the renderer needs the state after all earlier commands.
The renderer returns the pixels or reports a failure.
The drain gives the pixels to the transport and resumes with the next item.
The transport writes the PNG and the base64 text. Each capture keeps the pixels of its own barrier.
A renderer failure or an encoder failure gives one refusal to that client.
For a job, the start and the reply occupy separate positions in the queue.
A capture includes the result only if the reply precedes the barrier.

For an [instrument capture](../agents/http-api.md#get-v0capturepng), the frame thread marks the vertices of the page.
Each piece reserves space on the page before the renderer receives its draw lists.
The display keeps that selection when it adds the lists of the piece.
The capture omits window controls and approval marks, even when they share a draw list with a panel.

The Luau controls and the run bar submit `run.set_param`, `run.action` or `run.pause`.
A Luau slider that is bound to a value or to a state submits `control.set`.
The runtime of a blueprint does not know a command queue, because the same runtime draws in the app and in a browser page.
It collects the commands of one draw, and its host takes them after the draw.
The app submits them to the session queue.
The page of a browser session sends them to Caliper API with the ID of the instrument that the page shows.
The page of a viewer link applies `control.set` to its own copy of the values and refuses each other command.
The session records each completed edit of the run and publishes a `control` event.
The run bar and the blueprint read the same pending requests and producer replies.

A slider that moves submits previews.
A preview is the same command in the same queue, with the same checks and the same visible refusal.
It has no journal entry and no `control` event, because both record completed edits and the person can still replace the value.
The script can use each preview at a checkpoint, and the `run` events then report the value that the script applied.
The release submits the committed value as a command without the preview mark.
That command gets the one `control` event, and a run command also gets the one journal entry.
`control.set` has no journal entry, because it changes the view and not the data of the workspace.

A control that a person uses shows the refusal of its command and the reason.
A blueprint control shows it in the tooltip in which a disabled control gives its reason, with the words of a panel notice.
The run bar shows it in the notice that also shows a refusal of the script.
A later success of the blueprint control removes its refusal.

The app hub checks the viewer, the stream and the producer before it submits a run control.
The hub keeps the packet, and the command claims the route as its last step.
If the viewer or the producer left before the claim, the command fails, and the journal records the failure.
The packet of a claimed route keeps its place in the send queue of the producer.
A viewer disconnect keeps the claimed control active, but a producer disconnect ends the session and removes the routes.

For an active route, the end of the command wakes the hub.
The hub then sends the packet or returns the reason of the refusal to the viewer.
The hub thread owns the socket and returns the reply with the viewer's request ID.
A stand-alone relay has no workspace or journal.

A [command job](../reference/wire-protocol.md#command-events) returns its ID on the first drain after approval.
The workspace owns one command worker because a loader run or file change can depend on the previous write.
The drain keeps the caller's arguments while a job waits.
When an earlier job releases a resource, the drain grants the next claim.
Only then does it read the document, history and store for that job.
A save thus follows a rename of the same document.
The worker receives values, immutable snapshots and store handles.
Its function cannot capture the session.
It can report progress but cannot change the session.
It posts a reply to the queue, then the drain applies the change and publishes the end.
The end of a command job carries the answer of the command: the result of a success, or the code, reason and location of a failure.
The answer belongs to the connection that submitted the command, because job IDs are sequential and an answer can hold the data of the person.
The server makes a random identity with each token, and puts it into each request of that token (`CommandInvocation::connection`).
The job stores that identity as its owner at admission (`CommandOwner` in `src/core/commands/command.h`).
`event_json` writes the answer and the argument in the label only for a reader that the owner allows.
The owner allows the same connection and the local window of the person. An empty identity allows the person alone.
`approval.result`, `approval.cancel` and `job.cancel` use the same rule.
Every other client follows the same job states without the answer, live and in a snapshot alike.
[Answer Owner](../agents/run-control-and-events.md#answer-owner) lists the connection of each client.

Only the owner of a headless queue can call `Session::follow_job` between drain turns.
If the worker detects cancellation before the first leg, it posts its reply without `Started`. When the worker starts an accepted job, it publishes `Started` before it posts its reply. The queue mutex orders that publication before the drain takes the reply.
The drain publishes the end before the follower reads the result.
If cancellation withdraws the job before pickup, the drain publishes the end itself.
After pickup, only the worker reply can end the job. Other threads can subscribe with `submit_following`.

The loader store has one write connection, behind one handle that cannot be copied (`StoreWriter` in `src/core/loaders/store.h`).
The command jobs lend that handle to the job that holds the store writer claim, from the grant to the reply.
Each other use of the store gets a read connection, and the type of that connection has no write function.
Thus the compiler refuses a store write through any object other than the handle.
The drain moves the writer into the input tuple when it grants the claim.
A query gets a separate read connection.
The app can accept other commands and draw the open document during the job.

The session reads the first loader catalog when it opens the workspace.
After a change, the writer reads the recipes and source descriptions on its worker thread.
The drain publishes both lists when it applies the reply.
The catalog, blueprint checks and approval rules read this version without a database query.

`catalog.sample` starts a read job without a resource claim.
The job reads the selected provider and returns the sample in its end event.
The drain discards a loader sample if the loader catalog changed during the read.

A frame requests a read job for each new table query, stored tensor or metric.
A read uses its own store handle and needs no resource claim.
The session and private cursors share the same inputs before the resolver applies the cursor.
Each reply belongs to one document, run, catalog revision and source generation.
A later revision cannot use that reply.
Each panel keeps its previous data during the read or shows the loading bar until the first result.

### Resource Claims

A resource is a thing that two pieces of work cannot use together.
The command path has three: the writer of the loader store, the workspace files and the history.
Each row of the command table declares the resources that its command needs, with the mode shared or exclusive.
Two shared claims on one resource can exist together, and an exclusive claim excludes each other claim.
The claim table (`src/core/session/claims.h`) belongs to the drain, thus it has no lock.
The drain decides each conflict at admission and never waits, because the frame thread must draw the next frame.

A job holds its claims from admission to its reply.
A job that needs the store writer or the workspace files of an earlier job waits as a job: its receipt returns at once, and it starts in the reply turn of the holder.
Thus jobs that need the same exclusive resource run in the order of their admission, and the worker count is only a capacity.
An immediate command promises its result in its own drain turn, thus it cannot wait.
It ends at once with `command.busy`, and `error.job` carries the ID of the job that holds the resource.
The caller follows the end event of that job and submits the command again.

Nothing waits for the history.
A history move changes what each later workspace edit means.
An earlier job can also add a step above the step that the caller selected.
The drain thus refuses a workspace change during a history move and refuses a move when an earlier job holds a required resource.

Each command that changes the workspace shares the history, because it files its undo step in one drain turn.
`history.undo` and `history.redo` are immediate when each step holds only document records.
When a step holds a loader record or a saved instrument record, the replay needs SQL or file access, which the frame thread does not do.
Such a move is a job. It takes the history in exclusive mode, and the resources of its records.
The drain reads the complete move before the first write, so that no conflict stops the move after half a group.
Each such record runs on the worker, and the drain moves the history only in a reply turn.
Until the end of the job, each command that changes the workspace gets `command.busy`, also a job command.
A command that only reads does not claim the history. A read job that needs the workspace files of the history job waits as a job.
A history move never waits. It gets `command.busy` when an open job holds the history, the store writer or the workspace files that its steps need.

A job has one commit point, before its first change that a second party can see.
`job.cancel` before that point ends the job as cancelled with no change. For a history job, the history stays whole.
After that point the request answers `requested: false`, and the job reports its real outcome.
A job that no worker took ends on the drain in the turn of the cancellation: a job that waits for its claims, and a granted job whose leg still waits for the worker.

Caliper Web decodes the published frame in a browser session. The module keeps panel data when its generation and the catalog revision stay the same. The phase, wait and display options come from the new frame. A window keeps its own tab choice.

After the drain, the frame thread updates the live catalog and the programs. It gives the session the run transition, the project with its tab list, and the panels whose live source is behind the run. Then it calls `Session::publish_frame` before the draw. Only the app supplies elapsed time for playback. Audio playback uses the audio clock. Thus the immutable snapshot of the instrument includes the live data for this frame. The snapshot shares each part that did not change with the snapshot before it, and a frame with no change is the same object. It gives each panel of a moved panel kind as loading, settled or held. The snapshot supplies heatmaps, images, tables, histograms, series, point plots and text.

The frame thread takes one view of the step history before it reads the graph or a page.
Each instrument reads its own sources and cursor from this view.
The history lock ends before a provider call, evaluation or reply encoding.
The first write during a read copies the maps of ring pointers.
The receiver copies only the rings that it changes and shares the tensor and resource data.
The frame releases the view after resolution. A page with a private cursor takes its own view.

The command `panel.data` uses one view for the version check with `known`, the cursor and the panel values.
The command `cursor.get` uses one view for the cursor and the source ranges.
A sample that arrives after this read first appears in a later reply.

The step history owns the list of kept steps and its version. A copy for the next write retains the marks of the readers. Thus an append during a frame does not make the next read scan the full ring. A change to an earlier step can require a new scan from that step. The frames share the list, and each published list stays fixed.

After a live source disconnects, a named run keeps its history. A held cursor can still read those steps. At the live cursor, a direct tensor binding reports the state of the provider.

The step history gives the kept evaluations and the accepted pairs of an evaluation source as one part. The frames share the part until an evaluation, a pair or the live selection changes. Only the frames hold a part, and a part never changes. Thus a tensor that the history drops goes with the last frame that has it.

A page keeps the rows of its windows over kept steps. At a new step, the history gives the page the new value, and the page adds one row. The tensors of the frames share the memory of the rows, and a row that a frame holds never changes.

The snapshot holds one page for the instrument of the app window and one page for each other instrument that a browser window shows. `Session::Impl::select_browser_pages` makes the shown instruments equal to the ones that the windows name. `Session::Impl::show_programs` gives the same instruments to the program host, which runs their programs in the script ([Program IDs in the Script](../agents/gpu-programs.md#program-ids-in-the-script)). The page of Caliper Web names no window and no instrument, thus it gets the page of the app window. Its tabs send `instrument.open`. A browser window ends with its waiting request, with another choice or with its browser session. The frame loop gives the connection of the present browser session to `Session::keep_browser_windows` before the session advances playback.

Rendered instruments read resolved data on two display paths. In the app, `BlueprintRuntime` takes heatmaps, images, tables, histograms, series, point plots, text, scenes and pieces from the frame snapshot. The session resolves every tab. Each window chooses its own tab. It draws the instrument with ImGui, ImPlot, and `caliper_gfx`. The browser instrument page reads `page.snapshot` with a viewer token or a browser session token. For a page that follows the app cursor, the answer is the published frame snapshot. A separate encoder thread writes the snapshot as JSON. The WebAssembly blueprint runtime reads it into a local mirror and draws on one WebGPU canvas.

The controls of the open instrument read their values, limits and run state from the same frame. A run command carries the attachment of the script that the frame shows. The session refuses the command if another script replaces that script before the next drain.

A piece reads the state variables, parameter values, resources, picks and cursor of the same frame. A piece can submit `state.set`, `selection.input`, `selection.set`, `cursor.step` and `cursor.set`. The next drain applies the changes. A window keeps its own hover and upload state.

Caliper App checks the pins before it starts the Stroke Evidence controller. The check reports unsupported pins only for a complete group because other instruments can use individual pieces. The panel header for the first unsupported pin shows the piece name and version. The app checks the pins again after a blueprint change.

The ink of Stroke Evidence belongs to the pad of the app window. A browser page sends pen input with `stroke.input`, and the session puts all pen input into one order. The frame snapshot gives the pad the input that it did not paint yet. After the draw, `Session::set_page_ink` takes the ink with the last input that it has, and the next snapshot gives this ink to each window of the person. A page paints its own input over the ink until the ink has it (`PagePen` in `src/runtime/blueprint_runtime/page_pen.h`). Two windows can draw at the same time. For each open stroke the pad also keeps the ink without that stroke, thus a cancel removes one stroke and keeps the other one.

The queue numbers each command that it completes, except a command with the effect `read`. A refused command also gets a number. Each frame has the number of the last command that it includes. A window keeps the value that its newest `state.set` asked for until a frame includes that command, or until the command fails. During that time its pieces read this value and not the older value of the frame. A window sends no command for a value that it has. It does not send a refused value again while the piece repeats the request and the value in the frame stays the same.

The cursor has the same rule for the transport and for a step slider. The next request of the window starts from the cursor that it asked for. The other parts of a piece read the cursor of the frame.

Each draw of Stroke Evidence services uploads and collects results from the panel workers. The linked panels can show the new step after the uploads and the worker results are ready.

Caliper App and Caliper Web use the same draw order for the status strip, instrument and page cover. Each window checks the source phase of its visible panels in the frame. It also waits for its own GPU uploads and first draw. A panel in a hidden tab does not delay the cover.

The session keeps the latest command refusal for each panel. A successful reply clears the notice. The notices expire when the document, run or script attachment changes. After Detach, the page discards late evaluation replies from the previous attachment. The app and browser read notices from the same frame.

A scene uses the entity data, selection and cursor of the published frame. The frame thread takes each batch of scene messages before it publishes the catalog. The message sequence changes the generation of the stream. The view keeps the scene until the next batch. Each window owns its camera and its GPU objects. A pick sends `selection.input` with the fields of the displayed item. The drain records those fields even if the source changes before the command arrives.

The scene keeps a click pending until the GPU returns the requested entity and program picks. A drag can move the camera while the click waits for a result.

Bound text and plot annotations read the cursor, values, picks and run parameters from the published frame. A series draws its cursor line at the same step. A click puts `annotation.pick` in the command queue after the draw. The next drain sends the pick event with the annotation id and plot coordinates. The panel keeps its selection.

## Hosted Runs and Interpretability RPC

`ModelRunner` and `RunConnection` (`src/core/runner/`) manage out-of-process training scripts and hosted inference runs (`sdk/python/caliper/interp/_hosted.py`). When `run.start` or `run.stop` runs on the frame thread, `ModelRunner` spawns or signals the child process without a wait on process I/O. The handler returns immediately. The run then has the state `starting`, or its field `stopping` is true. The background runner thread watches for the link file of the run in `run-links/` of the app-data folder and opens a dedicated `RunConnection` WebSocket with capability `controls`. It subscribes to series views for `run:<id>/<view>` catalog sources and asks the app to attach on the next frame.

```mermaid
sequenceDiagram
    participant Client as "Agent or UI Client"
    participant Session as "Session and RunControl"
    participant Connection as "RunConnection and Hub"
    participant Controls as "Python Controls"
    participant Service as "InterpretationService"
    participant Pub as "Publish and Caliper Net"

    Client->>Session: "trace.run or feature.examples"
    Session->>Connection: "CONTROL op interpret (<= 256 KiB)"
    Connection->>Controls: "Caliper Net wire-protocol CONTROL frame"
    Controls->>Service: "submit() into 32-slot queue"
    Service-->>Controls: "Immediate status queued"
    Controls-->>Connection: "CONTROL_REPLY queued (request_id)"
    Note over Service: "Next step or inference boundary on run thread"
    Service->>Service: "Run TransformerLens or circuit-tracer work"
    Service->>Pub: "Verify _WatchLease under _programs._LOCK"
    Pub->>Connection: "Publish live:trace.* or live:examples.* atomically"
    Service-->>Controls: "Deferred ok or error (same request_id)"
    Controls-->>Connection: "CONTROL_REPLY ok or error"
    Connection-->>Session: "Deliver final command output"
```

Interpretability and intervention commands travel over the same run link as ordinary controls without a second socket. Interpretability commands (`run.eval` and the `feature`, `trace` and `patch` groups of the [MCP Command Reference](../reference/mcp-commands.md)) and intervention commands (the `intervene` group) enter `Session`. `Session` delegates each call to `RunControl` (`AppRunControl` for the attached script or `ModelRunner::control_of()` for a managed run). That control handle sends `CONTROL` frames over the wire protocol through `RunConnection` or `NetSource` and `Hub`.

Interpretation calls use op `interpret` under capability `interpretation` with a 256 KiB (`262,144` byte) JSON payload cap (`CALIPER_NET_INTERPRET_MAX_BYTES`). `sdk/python/caliper/_interpret_protocol.py` also enforces strict limits on string length, list length, depth, and value count. Interventions use op `intervene` under capability `interventions`, while free-text parameters travel under capability `text_params` with a 4,096 UTF-8 byte limit (`CALIPER_NET_PARAM_TEXT_MAX`).

Inside Python, `Controls` (`sdk/python/caliper/_controls.py`) routes inbound `interpret` requests to `InterpretationService` (`sdk/python/caliper/interp/_service.py`) or `HostedService` (`sdk/python/caliper/interp/_hosted_service.py`). A `run.eval` request goes to the evaluation service (`sdk/python/caliper/_watch_eval.py`) instead. In the other services, `trace.status` returns `ok` immediately from cached state. Every other request enters a bounded 32-slot queue (`interpret.busy` when full) and triggers an immediate `CONTROL_REPLY` with status `queued`. That immediate reply prevents recursive re-entry and keeps model code off network threads. At the next `caliper.step()` checkpoint in training or `HostedInference.boundary()` in hosted inference, `InterpretationService.step()` drains queued items on the run thread.

Before publication, the service opens `_publication_scope` (`sdk/python/caliper/interp/_publish.py`), which captures a `_WatchLease` with the active `_programs._WATCH_EPOCH` and model identity. Model computation runs unlocked so long attribution passes or patch sweeps never stall wire threads. When tensors finish, `_publish_many` acquires `_programs._LOCK` briefly and rechecks the watch lease. If the watch changed, `_publish_many` refuses the write with `interpret.watch_changed`. Otherwise it replaces the full tensor group (`live:trace.*`, `live:examples.*`, `live:output.*`, or `live:patch.grid`) atomically. After publication finishes, the service sends one deferred `CONTROL_REPLY` (`ok` or `error`) with the original `request_id`.

## Thread Ownership and Lock Rules

[Threads and Data Flow](system-architecture.md#threads-and-data-flow) gives the ownership rules for every thread. This section gives the objects, locks and queues of each thread.

The frame loop in `src/app/application/frame_loop.cpp` runs on the desktop frame thread. The methods in each source file share one `CaliperApp` instance. The frame loop submits the frame and processes capture before it handles Home or Detach. The methods in `src/app/application/instruments.cpp` close instrument and blueprint pages. The methods in `src/app/application/live.cpp` close the live page or detach the live session.

When a pen trace is active, the frame thread samples process CPU time before it supplies the scripted input.
On macOS and Linux, `process_cpu_us()` adds the cumulative user and system CPU times from `getrusage(RUSAGE_SELF)` in microseconds.
The service returns `-1` if the sample is unavailable.
The pen trace stays inactive on Linux because the adapter supplies no trace directory.

The desktop frame thread holds exclusive ownership of `CaliperApp` (`src/app/application/application.h`), `BlueprintRuntime`, `DrawRuntime`, `SceneView`, `ScenePieces`, `caliper_gfx::Backend`, and `caliper_live::Source`. [Threads and Data Flow](system-architecture.md#threads-and-data-flow) gives the work that it never does. Within `caliper_gfx`, only asynchronous GPU completion handlers run on driver threads to record finished serials. `AppSession::frame()` enforces its 4 ms command drain budget on this thread.

Each live UI piece in Caliper App has a worker thread that owns its Luau VM and private UI context. The frame thread sends input and source snapshots, owns the renderer, and replays complete frames. It also keeps the scene images of each draw, because only this thread can release them to the renderer. Caliper Web runs live pieces in slices on the main thread of the page. It replays complete frames between slices. Offscreen tools such as `panel.render` and `blueprint.check` run synchronously with a Luau step guard. See [UI Pieces](piece-interfaces.md#complete-frames).

A native worker can finish a widget draw without help from the frame thread. A scene or texture request needs the frame thread to supply a result before the worker can continue. The frame thread can collect the completed draw in the same display frame if the budget permits it.

When the frame thread publishes an earlier draw, the panel keeps new input in a batch for the next draw. The panel processes that batch even if the next display frame has no new input.

Background host threads use small mutexes or thread-safe queues. `Hub` runs one asynchronous `poll(2)` loop. `ApiServer` encodes raw PNG requests on its own thread. The snapshot encoder writes the results of `page.snapshot` and `capture.frame`. `ModelRunner` runs one poll thread and guards its run table with one mutex. The runner thread owns each `RunConnection`.

Other host subsystems use small dedicated threads for I/O and DuckDB summaries. `AcpClient` runs dedicated JSON-RPC reader, writer, and stderr threads that push `AcpEvent` values into a bounded queue polled on the frame thread. `MetricsCatalog` refreshes DuckDB series summaries on its own thread every 250 ms by default. `NetSource` copies wire snapshots into its four-slot Metal buffer ring on a network thread and takes its slot mutex only across index swaps.

Python streaming separates model execution from network transport to protect throughput and prevent lock inversion. The model run thread executes training steps, `caliper_producer` GPU compute, and `InterpretationService.step()`. With the native sender, the `caliper.net` pump thread releases the GIL while it waits in `_netio`. It wakes to poll `torch.mps.Event` completion and dispatch control messages. The C++ `_netio` thread handles sockets, upgrades, latest-wins frame output, and sends completely without the GIL under one C++ mutex.

With the Python sender, the pump shares an event loop with each connection's reader and writer. When a change arrives during a pass, the pump gives ready tasks a turn before the next pass. Thus the writer can send a snapshot even if the producer queues another snapshot on every pass. The pump stays active during this turn and processes new changes on the next pass. If the view list changes, the pump announces the new list before it enters the idle wait.

Additional daemon threads handle shared-memory publication (`caliper.publish`), control heartbeats (`caliper.controls`), selection detail queries (`caliper.details`), program relays (`caliper.programs`), and POSIX parent-process watch (`sdk/python/caliper/_managed.py`). Neither model computation nor WGSL shader compilation (`caliper._producer.prepare`, which releases the GIL) ever holds `_programs._LOCK`. Python acquires `_programs._LOCK` only for brief metadata updates, watch lease checks, and atomic tensor swaps. As a result, the run thread never stalls on network handlers or shader compilation. At the end of the stream, `caliper.net` waits for the program thread, and thus the script ends after the compile in progress. Ctrl-C does not end this wait, because Python also runs a signal handler only after a native call returns ([Execution of Python signal handlers](https://docs.python.org/3/library/signal.html#execution-of-python-signal-handlers)). The script then keeps the exit status that Python gives it.

<!-- by hand: The owners and modules in each row assign work and synchronize their threads. Caliper Web also uses the browser event loop. -->
| Thread | Owner | Responsibility | Synchronization |
|---|---|---|---|
| Desktop frame thread | `CaliperApp` (`src/app/application/application.h`) | Window events, ImGui, `BlueprintRuntime`, `SceneView`, `DrawRuntime`, `caliper_gfx::Backend`, 4 ms drain | Sole owner of changes to the session |
| Native UI piece thread | `UiLivePanel` (`src/runtime/interface_engine/platform/worker_native.cpp`) | Luau VM, private UI context, module load, and draw | Receives input and source snapshots, returns complete frame results |
| Browser page thread | Caliper Web | Browser events, Luau slices, and WebGPU replay | Keeps each private context across slices |
| Host job workers | `JobSystem` (`src/core/jobs/job_system.h`) | Instrument `caliper.jobs.v1` tasks | Job events |
| Command worker | `CommandJobs` (`src/core/session/command_jobs.h`) | The worker legs of granted jobs: queries, imports, loaders, instrument files, piece scans or removal, and history records with SQL or file access | Claims on the drain, queue reply and job end |
| Wire hub thread | `Hub` (`src/protocol/net/hub.cpp`) | Asynchronous `poll(2)` over WebSocket streams and HTTP endpoints | Single-thread socket owner, thread-safe `respond()` and `stop()` |
| Capture encoder thread | `ApiServer` (`src/app/api/api_server.cpp`) | Off-frame RGBA8 to PNG conversion for `/v0/capture.png` | Mutex-guarded capture queue, answers through `Hub::respond()` |
| Model runner thread | `ModelRunner` (`src/core/runner/model_runner.cpp`) | Child process monitor, `RunConnection` I/O, log rotation, series retention | One mutex over run table, `RunConnection` on runner thread |
| Network source thread | `NetSource` (`src/runtime/live/live_net_source.mm`) | Viewer WebSocket I/O, copies into 4-slot Metal ring, scene queue | Short mutex for slot indices and inbound queues |
| ACP I/O threads | `AcpClient` (`src/agent/acp/jsonrpc.cpp`, `acp_client.cpp`) | Agent stdio reader, writer, and stderr capture | Bounded thread-safe `AcpEvent` queue polled on frame thread |
| Metrics summary thread | `MetricsCatalog` (`src/runtime/catalog_providers/metrics_catalog.cpp`) | Periodic DuckDB `GROUP BY` summary refresh (250 ms default) | Short summary mutex, frame thread never queries DuckDB |
| Python run thread | User script or `HostedInference` | Training loop, `caliper.step()`, `caliper_producer` passes, `InterpretationService.step()` | Unlocked during model compute, brief `_programs._LOCK` on publish |
| Python pump thread | `caliper.net` (`_net_native.py` or `_net.py`) | Polls MPS completion events, publishes data, dispatches inbound `CONTROL` frames | Waits in `_netio` without the GIL or shares the Python event loop with readers and writers. Queues `interpret` via `RLock`. |
| Native sender thread | `caliper._netio` (`sdk/python/src/_netio.cpp`) | Socket accept, HTTP assets, wire frames, latest-wins snapshot and series sends | GIL-free C++ thread, one mutex per poll round |
| Python helper threads | `_ring.py`, `_controls.py`, `_controls_selection.py`, `_net_programs.py`, `_managed.py` | Shared-memory publish, control heartbeat, selection details, program relay, PID watch | Dedicated locks or queues, never run model forward passes |
