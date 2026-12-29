# Owners and Ends

This page lists each thing in Caliper that lives for a time and then ends: each session, job, worker, run, stream, connection, child process and GPU object. For each thing it gives the owner, the statement that ends it, and each place where a side still concludes the end from a loss or from time. [State Changes and Threads](code-conventions.md#state-changes-and-threads) in Code Conventions gives the rule, and [Data Flow and Threads](data-flow-and-threads.md) gives the work of each thread.

The last column of each table is the remaining work of the plan item Teardown and Stated Ends. A row is complete when that column says None. The page keeps the rows and loses that column when each row is complete.

## End Rule

Each thing has one owner. The owner ends the thing with one statement that carries the reason. Each other side waits for that statement.

A side can learn of an end in three ways. A statement of the owner is a message, an event or a state with a reason. A statement of the kernel is the exit status of a process, an exit event of a process, the release of a lock that the kernel held for a process, or the end of a local connection that only one process held. Silence is a time limit, a missing heartbeat, a poll of a process ID, an empty queue or a closed pipe.

The first two ways are evidence. Silence is not, because a lost connection and a finished run need different reactions. A statement of the kernel proves only that the owner is gone, thus it gives the reason `lost`. A process that the kernel killed states nothing. Thus the release of each object that two processes share must depend on a statement of the kernel, and not on a message of the process.

The wire protocol names five reasons in BYE. They are `normal`, `cancelled`, `shutdown`, `replaced` and `error` ([Close Codes](../reference/wire-protocol.md#close-codes)). A loss means that the peer received no end statement.

## Session and Jobs

The session sequence is the thread that drains the command queue: the frame thread in Caliper App, and one thread in a headless host.

<!-- by hand: No declaration states the owner and the end of each object of a session. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Session | `AppSession` in Caliper App (`src/app/builder/app_session.cpp`) or the main function of a headless session | The command `session.close` starts the close in the queue. The `session` event states the reason and seals the event stream after command jobs and local workers end. | Caliper App submits the command at quit and for a workspace change. Home retains the open document and the attachment. |
| Command queue | `Session` (`src/core/commands/queue.cpp`) | The queue closes admission and requests cancellation. The drain applies replies, joins the idle command worker and answers refused items with `command.shutdown`. | Cancellation can interrupt a workspace lock wait before commit. The `shutdown` call can wait between replies when the owner draws no frame. |
| Command job | The session sequence, through `CommandJobs` (`src/core/session/command_jobs.cpp`) | The job event with the state `done`, `failed` or `cancelled` and the field `end`: `normal`, `error`, `cancelled` for a request of a client, or `shutdown` for the close of the session | None |
| Approval | The session sequence, through `CommandRegistry` | The approval event with the state `allowed`, `denied` or `cancelled` and a reason text | None |
| Host job | `JobSystem` (`src/core/jobs/job_system.cpp`) | The job event at the return of the worker function. If the worker observes cancellation, `end` identifies the first request. A client requests `cancelled` and a session close requests `shutdown`. | None. Caliper App waits for each worker to return and joins it before it releases the instrument. |
| Job during a failed launch | `InstrumentLoader` and `JobSystem` | If `initialize` returns false, the loader requests cancellation for that instance. It calls `destroy` once after the last join. If `initialize` throws an exception, Caliper App requests the cancellation, and the instance stays for a restart or for the close of the loader. | A catalog refresh retains the old entry until the jobs end. A restart fails until then. |
| Workspace open job | `AppSession`, through a host job or its own thread | The state `ready` or `failed` of `AppSession` under its mutex. After `failed`, only an action of the person or a command of a client starts a new open. A frame never does. | A close during an open waits for adoption or failure. The worker does not read the cancel flag. |
| Command script | `AppSession` | The line `done` of the results file | None. The thread ends when the queue answers `command.shutdown`. |
| App without the builder and embedded host | The app or the embedded core | Without the builder, the app calls its hooks directly and joins host jobs. The embedded host joins jobs before release on a frame fault, replacement or unload. | Without the builder there is no session event. |
| Page follow and preview | The session | An update with no page ends a page follow with a shutdown reply. Commit or discard removes a preview. | An unanswered follow closes its window record on destruction. A read can detect preview expiry before the idle check removes it. |
| Workspace file lock | The file job or the open worker | The owner releases the lock when it closes the handle. | A cancel request can interrupt the wait in a file job. The worker that opens the workspace has no such control when it cleans the staging folder. |
| Metrics run and query of an instrument | The instrument and the store service | The instrument ends its metrics run. The query owner releases the Arrow stream. The receiver checks the final marker of the IPC stream. | The service also ends open metrics runs at loss of the lane. Both paths set the same `done` flag. |
| Job follow | The CLI, Python agent or instrument list in the browser | Each reader follows the job receipt to the final result. After a gap, it requests a snapshot. | An empty answer or a missing job can cause the reader to report loss. |

## Workers

A worker is a thread that an object starts for its own work. The table gives each start site in product code.

<!-- by hand: The start and stop paths of the owners in each row determine how their workers end. The last column records the work that remains under Teardown and Stated Ends. -->
| Worker | Owner | End Request and Observation | End From a Loss or From Time |
|---|---|---|---|
| Command worker | `CommandJobs` | A stop flag under the job list mutex after the last job end, then a join of the idle thread | None |
| Headless drain thread | `CommandQueue` | The closing state, then a join in the destructor | None |
| Session state writer | `SessionStateWriter` (`src/core/session/session_state.cpp`) | A closed flag, one last write, then a join | None |
| Snapshot encoder | The gateway of `AppSession` (`src/app/api/snapshot_encoder.cpp`) | A stop flag, a join, then the answer `command.shutdown` for each write that waits | None |
| Hub thread and capture encoder | `Server` (`src/app/api/api_server.cpp`) | A stop flag, the answer 503 for each call that waits, then two joins | At quit, the hub writes each final HTTP reply until the socket would block. An abort can discard the rest. |
| Event wait thread of Caliper API | `EventRing` | The reader returns after an event, cancellation or session close. The ring joins the reader after queue shutdown. | None. |
| Stand-in server acceptor | `CommandServer` (`src/core/session/platform/command_server_posix.cpp`) | A wake pipe, then a join | A poll each 250 ms covers a failed write to the wake pipe. |
| Stand-in connection thread | `CommandServer` | The same wake pipe, then a join | The queue answers each command. A follow ends when the socket becomes readable. |
| Model runner thread | `ModelRunner` (`src/core/runner/model_runner.cpp`) | A stop flag, then a join | The loop wakes each 20 ms. |
| Metrics summary thread | `MetricsCatalog` | A stop flag, then a join in the destructor | None |
| Network source thread | `NetSourceImpl` (`src/runtime/live/live_net_source.mm`) | A stop flag and a wake of the socket, then a join in the destructor | The loop polls in slices of 50 ms. |
| Native sender thread and upstream thread | `NetSender` (`src/protocol/net/net_sender.cpp`) | A stop flag and a wake, then a join | None |
| Program thread of a script | `ProgramsPort` (`sdk/python/caliper/_net_programs.py`) | A closed flag and a wake, then a join by the network thread at the end of the stream. The join waits for the compile in progress, and the installs that still wait do not start. | None |
| Agent reader, writer and error output threads | `JsonRpcPeer` and `AcpClient` (`src/agent/acp/`) | A stop flag, then joins | The reader and the writer check the flag each 25 ms. The end of the agent output closes the peer. |
| Side chat start threads | `SideChat` (`src/app/builder/side_chat.cpp`) | An abandoned flag, then joins in the destructor | The destructor waits for each agent stop, on the frame thread. |
| Inline chat worker | `AcpWidgetAgent` (`src/app/builder/inline_chat_acp.cpp`) | Close queues a request to cancel the turn. The destructor sets the stop flag, joins the worker after its queued tasks and shuts down the client. | The worker polls the active turn up to the cancellation limit before it requests session close. |
| Settings probe threads | `AgentSettings` | The owner requests cancellation and joins the workers. The workers wait for their child processes. | The probe uses the configured silence limit. The wait for exit has a separate limit. A feature install has a limit of 30 minutes. |
| Demo probe threads | `DemoFeatureProbe` in `src/app/application/demos.cpp` | Cancellation can move a worker to the retired list. At shutdown, the frame thread cancels and joins active and retired workers. | The probe allows 8 s for output. After the output ends, it allows 2 s for exit before it requests termination. |
| Recent workspaces worker | `RecentUpdates` in `src/app/application/workspace.cpp` | A stop flag, then a join in the destructor | None |
| Piece thread | `UiLivePanel` (`src/runtime/interface_engine/platform/worker_native.cpp`) | A cancel of its service channel | A thread that ended is collected only when the next panel retires. The others are joined in a static destructor at process exit. |
| Parent watch of an instrument process | `ParentWatch` | The kernel reports parent exit. A normal return from the child closes the watch and joins the thread. | None |
| Instrument service lanes | `Server` (`src/runtime/instrument_process/service_server.cpp`) | A cancel and a disconnect of each lane, then a join in the destructor | A failed read ends a lane. A store call ends after 10,000 ms. |
| Query watchdog | The caller of the query (`src/core/loaders/db.cpp`) | A done flag, then a join | The watchdog interrupts a query after a time with no progress. |
| Feed provider thread | `Provider` on macOS and Windows | An explicit stop or the destructor sets the stop flag and joins the thread while `FeedStore` still exists. | The thread checks the stop flag between samples and during each pause. |
| Reaper for detached processes | The app process (`src/app/platform/detached_posix.cpp`) | A worker calls `waitpid` for each detached child and discards the status. The process joins the workers at exit. | The worker also returns if the wait fails for a reason other than `EINTR`. |
| Renderer trace writes | `MetalRenderer`, as a dispatch group | None | `shutdown` waits for the group with no bound. |
| Status and log workers | The instrument process | At stop, the main thread sets a deadline, wakes the workers and joins the status worker before the log worker. | A failed call can disconnect the client. |
| MNIST training and viewer | The instrument, presentation or command-line trainer | The instrument checks cancellation and ends the metrics run at scope exit. The presentation joins its worker after `train_done`. | The wait for attachment can expire. The trainer can close the session while the viewer stays open. |
| Mouse trace | Caliper App | The frame thread removes the monitor and closes the file at cleanup. | The trace stops at its record limit. |
| Python agent and harness | The Python event loop and the harness client | A prompt returns a stop reason and sets the session idle. The harness can cancel a turn at an interrupt or deadline and shuts down its client. | Input loss fails pending calls. After a grace period the loop cancels and collects tasks without a join of the input thread. Session close can expire before a turn ends. A local model stream can end without proof of remote completion. |
| Python events, publisher and programs | The network server, publisher and `ProgramsPort` | A stop marker ends dispatch after the current callback. Stop wakes the publisher. The exit path waits separately for pending writes. Detach closes the program queue and joins the worker after the current compile. | An install can expire while the viewer is absent. |
| Control and selection requests | Python timers and selection worker, or `ControlsState` in C++ | The timer thread exits when its queue is empty. The selection owner refuses new work, clears the queue and joins the worker. A detached C++ worker answers through a promise. | A deadline can remove a control action or end the wait for details before the callback returns. |
| Python and C++ watches | `WatchHandle` | Removal withdraws publications. Python removes its hooks and closes evaluations. C++ waits for callbacks on other threads. | A closed evaluation refuses new calls. |
| Training, render and program workers | The Python window, render owner and C++ program manager | Window close stops publication and waits for the training callback. The render worker finishes queued work before its owner joins it. | The final flush can expire. A detached program worker waits for the backend release count to reach zero before it releases imports. |

## Runs

<!-- by hand: No declaration states the owner and the end of each run and process. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Managed run | `ModelRunner` | The kernel supplies the exit status. The final run event states `exited` or `failed` and gives the reason in `end`. | A start fails after 120 s without a link file. |
| Stop of a managed run | `ModelRunner` | With an open connection and a positive interval, the runner requests a stop at a script checkpoint. The final event gives the exit status if available and the end reason. | After a successful request the runner allows `kill_after_s` (10 s for `run.stop`). Otherwise it can send SIGTERM immediately. After 2 s it can send SIGKILL. |
| Managed runs at the close of the app | The runner thread | The stop action, then the `run` event with `end` set to `shutdown` after exit | The same escalation as `run.stop`. The app draws frames until the runner publishes the last event. |
| Parent watch in a managed run | The script process (`sdk/python/caliper/_managed.py`) | None | The script polls the parent process each 0.5 s and then exits with no BYE. Each viewer sees a loss. |
| Attached run on a direct stream | The script | BYE states the reason. Close drains output, and abort permits loss. | A killed script sends nothing. The viewer keeps its last frame. |
| Attached run through a hub | The producer | The hub records the BYE reason. A viewer with `session_ends` receives that reason or `lost` for a disconnect without BYE. | A viewer without this capability can read only `live` and `ended`. |
| Attached run through shared memory | The script, through `caliper_live_client_close` (`src/compute/live/live_client.cpp`) | The closed state in the control segment, and then the end of the connection. It has no reason. | The kernel ends the connection of a killed script. The viewer finds no closed state and reports the loss. The last frame stays available. |
| Loader process | The loader call (`src/core/loaders/python_loader.cpp`) | The exit status after completion, a cancel request or the time limit of the reader | Cancellation interrupts the pipe and exit waits. The worker stops the process group before it discards private output. A script can also change files outside its output folder. Caliper cannot undo those changes. |
| Agent process | `AcpClient` | The event `exited` with the exit code or the signal | A turn with no message for 30 s gets the state `stalled`. The stop waits at most 1,000 ms, sends SIGTERM, and sends SIGKILL after 3,000 ms. |
| Instrument process | `InstrumentLoader`, through `MetalSession` or `VulkanSession` | A half close of the frame socket requests cleanup. The frame thread checks for process exit and completion of the service threads. Normal page close can restore `Ready`. | Stop can set `Quarantined` before exit. A separate Stop during cleanup can kill the child. The parent watch ends the child if the parent exits. |
| Settings probe and demo probe processes | The probe thread | The worker collects the exit status or requests termination. | The settings probe uses its silence limit. A feature install has a limit of 30 minutes. The demo probe has separate limits for output and exit. |
| CMake, uv and demo tools | The CLI tool runner | The caller waits for the child after it reads the output. A cancel request for a demo can stop the process group. | The end of the output gives no exit status. |
| Checkpoint and hosted requests | `ModelRunner` and the hosted service | Stop can withdraw a checkpoint request. The public fork command refuses the request. The hosted service refuses queued work and waits at close for the active boundary and request. | Parent exit or a deadline fails a pending fork. Loss of routes or expiry of the controller grace period can release a pause. A managed run also checks for Stop. |
| Launch display, interpretation and history | `AliveHost`, the run connection and the session | An explicit finish or the end of a span updates the launch display. The connection records interpretation replies and removes refused subscriptions. A new history selection changes the epoch. A series update retains the largest step. | A disconnect can appear as a finished launch. A read on a closed connection can return `run.not_attached`. |

## Streams

<!-- by hand: Stream lists, the control table in shared memory, StreamFile, app.detach and session events signal stream changes. The last column records the remaining work. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Stream of a run on Caliper Net | The run | A stream list without that stream, or the end of the run | The end of the run, as the table Runs gives it |
| Stream in shared memory | The script | The removal of its row from the control table | A killed script removes nothing. The end of the connection tells the viewer about the loss. |
| Stream discovery record | The script (`StreamFile` in `sdk/python/caliper/_net.py`) | The removal of the file | A reader lists a record only while its owner lives: by the owner lock on Linux, by the process ID and the start time on macOS. |
| Viewer attachment to a run | The person through `app.detach` in the app window or the browser session | A `run` event states `attached` false and `end` normal. On an open connection the network source requests BYE `normal` and close code 1000. | The source aborts without a delivery guarantee. The frame thread releases the views and joins the source. The script continues. |
| Event stream of a session | The session | The `session` event. From the start of the close until the release of the session, a reader whose filter takes this event gets each job end and this event in one answer. A read after it answers `command.shutdown`. A bounded read answers at its time with the events of that moment. | None |
| Local client and device writes | The Python or C++ caller, live core and local writer | The caller closes the client explicitly or at scope exit. The writer checks an event or stream before release. The C++ destructor waits for busy writes and joins the worker. | Socket loss refuses pending admission. Without a child handle, Python can infer viewer exit from heartbeat age. An unknown write result retains the segment. |
| Network source and requests | The attachment, receiver and `ProgramSync` | Cancellation drops a pending source and answers the caller. The receiver admits only complete updates. The source can retain scans at reconnect and clears outstanding requests at the final end. | Loss of readiness resets install state and removal records. The title and Live page can show an end from liveness alone. Activity checks first for a new connection. |
| Caliper JS, the single WebAssembly view and local playback | The page and its clients | If the browser leaves a page without a cache entry, the page requests release of the session. The last shared view schedules close of its client. Reuse cancels that close. Static, mock and replay clients mark the end at close. | The single WebAssembly view ends on BYE `shutdown` and does not reconnect. Socket loss also stops this view. A failed replay reports its error. |
| Blueprint display and input | `BlueprintPage` and `SessionConnection` | Stop aborts reads and animation. Disposal releases the mount. The input pump answers each request. | Replacement, abort or an exception can give `NO_ANSWER`. |
| Native and browser audio | `AudioEngine` and `WebAudioPlayer` | The native player stops the device before release of the clip. A browser node ends at `onended` or an explicit stop. Disposal aborts the fetch and waits for the audio context. | End of input updates the native transport state. |

## Connections

<!-- by hand: Each peer, server or client in the Owner column handles its own close events. The last column tracks progress on Teardown and Stated Ends. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Caliper Net connection | Each peer owns its side (`src/protocol/net/ws.cpp`) | BYE with a reason, then a close frame with a code | A close with no frame is reported as code 1006, which no peer sends. A handshake with no answer for 10 s closes with 4003. A PING with no PONG for 20 s closes with 4004. The viewer treats both as a loss and connects again. Blocked output with no progress for 60 s and a close frame with no answer for 10 s end the socket. |
| Viewer to a stream or a hub | `NetSourceImpl` | BYE `normal`, `cancelled` or `error` with its close code sets the ended state. BYE `shutdown` does not, because the owner of the stream can start again. A hub states the end of a producer in the run list. | With `session_ends`, the hub reports `lost` if no BYE arrived. The viewer keeps the last frames and waits for the producer. |
| Run connection of a managed run | `ModelRunner`, on its thread (`src/core/runner/run_connection.cpp`) | The connection records a close or a goodbye. Process exit decides the run outcome. | After exit the runner polls the connection for up to 250 ms before it closes it. This limit can cut off the last data. |
| Hub at its stop | `Hub` | Close drains each peer. App quit requests abort with `shutdown`. A workspace change requests abort with `replaced` for viewers only. | An abort can lose output. The listener and producers remain active across a workspace change. |
| Caliper API request | `Server` | The HTTP answer | A call that the frame did not answer in 5,000 ms gets 504. After the frame takes a command, the server waits for the result. A dropped connection releases its event wait. |
| Stand-in command server request | `CommandServer` | The HTTP answer | The queue answers each command. A follow ends when the socket becomes readable. |
| Stop pipe of the stand-in host | The process, through `src/core/session/platform/api_stand_in_posix.cpp` | The exit of the process. A signal handler can still write on another thread after the main loop ends, thus no thread closes the pipe. | None |
| Caliper MCP input | The MCP client | The end of the standard input | The end of the input is the stop signal of the server. The server then waits 2,000 ms for calls that run. |
| Instrument frame socket | `MetalSession` or `VulkanSession` | The half close asks the child to end | A failed read ends the child loop. |
| Instrument service socket | `Server` in `service_server.cpp` | None | A failed read or a store call past 10,000 ms ends the lane. |
| Web client connection | `SocketClient` (`sdk/js/client/socket.ts`) | BYE `normal` with 1000, or `cancelled` or `error` with 1001, sets the ended state. BYE `shutdown` or `replaced` does not. | Close codes 4000, 4001, and 4002 set the ended state without BYE. Each other close starts a new connection. |
| HTTP exchange and hub routes | The transport and hub | The transport holds input for an upgrade or ends the exchange after output drains. Viewer loss drops unclaimed routes. Producer close can retire claimed routes. | A write or a request can expire. When age or capacity removes an inactive session, the hub drops its routes. |
| Python and C++ network pumps | The Python server or C++ session | The first close request sets the reason, closes admission and wakes the Python pump. It stops the listener, closes the ring and signals `_ended`. With the native sender it collects final events after close or abort. | The C++ session flushes output, stops controls and closes transports. It joins the pump unless the pump itself requests close. The destructor requests an abort. |

Each sender reports the end of the last connection in `stats()["last_close"]`, with the same fields. The C++ package gives the same facts in `ConnectionEnd`.

<!-- by hand: The stats methods in sdk/python/caliper/_net.py and sdk/python/caliper/_net_native.py report last_close. The C++ fields in ConnectionEnd use different names. -->
| Field | Content |
|---|---|
| `id` | The connection number |
| `requested_code`, `requested_reason` | The first close that the sender requested. Absent when it requested none |
| `code`, `reason` | The close frame of the peer. Without one, the code is 1006 and the reason is the cause of the end |
| `initiated_here` | True when the sender started the close |
| `delivery` | `sent` when the socket took all output through the close frame, and otherwise `lost` |
| `unsent_bytes` | The bytes that did not leave the queue |

The code 1006 follows RFC 6455 section 7.1.5. With this code, the reason is one of these causes:

- `the peer did not complete the close`: the close interval passed.
- `the peer stopped reading the socket output`: the write interval passed.
- `the peer closed the connection without a close frame`: the peer ended its TCP output.
- `the close did not wait for the peer`: an abort sent its close frame, or the peer sent a broken frame.
- `output aborted`: an abort discarded the output, and no close frame left.
- The text of the operating system for a socket error, such as `Connection reset by peer`.

The peer sends no receipt. A socket loss does not end a run. After a socket error, the Python sender counts only the output in its own queue, because asyncio clears its buffer before it reports the error.

A close of a Python stream first takes the server away from the calls of the script. Another thread can continue its training, but its later values do not enter this stream. The close thus sends a fixed amount of work. The pump also takes in each pass only the values that it found at the start of the pass. As a result, it always comes to the requests of the viewers and to the end of the server.

Three liveness rules end the link of a peer that is gone, and both senders apply them. The first is a PING with no PONG (`wire_pong_timeout_ms`). The second is blocked output with no progress (`ws_write_timeout_ms`). The third is a close frame with no answer (`ws_close_timeout_ms`). It is necessary because RFC 6455 section 5.5.1 permits no data message after a close frame, and PING is a data message.

The close interval starts when the last byte left the sender, thus it never limits the delivery. At its end the sender closes the socket and does not cancel the data that left. A peer that reads later still finds BYE and the close frame. The record then has the first request, the code 1006 and `sent`, because the socket took all output.

The Python sender examines blocked output one time for each write interval. It thus ends the peer between one and two intervals after the last progress. During a close it reads and drops the messages of the peer, because the close frame of the peer comes after them. After the close frame of the peer, each sender ends the connection when its output left. A peer that keeps its side open cannot hold it.

## Teardown Paths

At a workspace change and at quit, the frame thread submits `session.close`. It draws frames and drains replies until the session ends. The table gives the subsequent calls.

<!-- by hand: The cleanup calls in src/app/application, api_stand_in_posix.cpp, src/app/shot.cpp and embed_core.cpp determine the order and waits for each host. -->
| Path | Order Today | Waits on the Frame Thread |
|---|---|---|
| Quit (`cleanup` in `src/app/application/application.cpp`) | Chat, probes, Caliper API, providers, model runner, session, host jobs, instruments, live sources, blueprint page, services, renderer, window | The agent stop, the join of each probe, the joins of Caliper API, the join of each network source |
| Workspace change (`switch_workspace`) | Host jobs, instrument, chat, gateway, providers, model runner, blueprint page, live sources, session, host jobs, instruments, new session | The same waits without Caliper API, services and renderer. The previous session closes its files later, in the job that opens the next workspace. |
| Home or replacement of a library instrument (`leave_instrument_page`) | The jobs of this instance, then the instance | The app draws frames until the last callback returns. Other owners can still start jobs. An open that waits for cleanup reports `PENDING`. |
| Stand-in host at a signal | Queue, server, session | None. The main thread submits the close as a queue item and waits for the drain thread, which draws no frame. |
| Shot mode | Caliper API, session, blueprint page, host jobs, instruments, services, renderer | The joins of Caliper API when enabled, the session, and host jobs. Shot mode has no chat agent, probes, or network sources. |
| Embed host (`caliper_core_shutdown` in `src/runtime/embed/embed_core.cpp`) | Host jobs, instruments, live sources, views, services, renderer, UI contexts | The join of each host job |

The step for the services closes the three DuckDB stores of the process, for metrics, artifacts and data. It is their only end. The store objects have no static destructor, because the DuckDB close reads `thread_local` objects, and at exit the runtime destroys them first. A process that ends without this step leaves the write-ahead log of each database. The next open applies it.

At quit the app also draws frames until the instrument processes end and the worker for recent workspaces completes its updates.

## GPU Objects and Shared Objects

The column Orderly End says if the release runs only in a destructor, in an exit handler or at a message. A process that the kernel kills runs none of them. The last column says what such a process leaves.

### Objects Across Processes

<!-- by hand: No declaration states the creator, the release and the remains of each shared object. -->
| Object | Creator and Owner | Release | Orderly End | Left by a Killed Process |
|---|---|---|---|---|
| Control segment of a shared memory run, a POSIX segment without a name | The script (`src/compute/live/live_client.cpp`) | The close of the client, from the exit handler of Caliper Py or a destructor. The viewer holds a second reference through its descriptor and its mapping. | Yes | Nothing. The kernel frees the pages when the viewer lets them go. |
| Stream segment of a shared memory run, wrapped as a Metal buffer with `newBufferWithBytesNoCopy` | The script. Each tensor capsule holds a reference. | The removal of the stream or the close. The last reference unmaps the pages on the thread that frees the tensor. | Yes | Nothing, as for the control segment. |
| Viewer mapping of a segment and its Metal buffer | The viewer (`src/compute/live/live_run.cpp`) | The detach of the source (`src/runtime/live/live_core.cpp`) | Yes | Nothing. The kernel unmaps the pages of a dead viewer. A living viewer keeps the mapping of a dead script until a person detaches, because the death only changes the shown state. |
| Slot claim words in a stream segment | The viewer writes them, and the script reads them | The destructor of the viewer source resets them | Yes | The script resets them when the kernel ends the connection of the dead viewer. |
| Session record file and session socket | The script | The close of the client | Yes | The files stay until the next session list, or until the next script with the same token. |
| Lock on the token file of a session | The script | The close of the client | Yes | The kernel releases the lock, which proves the end of the script. |
| Drawable surfaces of a window as IOSurfaces of a `CAMetalLayer` (`src/runtime/renderer/platform/metal_renderer_mac.mm`, `src/runtime/live/viewer_main.mm`) | The window owner gives WindowServer a reference to each visible drawable. A hidden Caliper App window uses an offscreen target without a `CAMetalLayer`. | The owner releases the layer and closes the window. | Yes | WindowServer and the driver must release their references when the connection closes. An audit found about 37,700 surfaces of dead processes. No measurement established the cause. |
| IOSurface of an instrument process | The instrument child (`src/runtime/instrument_process/platform/shared_surface_mac.mm`). The app looks it up from a Mach port and makes a texture. | The child replaces it at a new size. The app holds its texture until it destroys `MetalSession`, after it reaped the child. | No name exists | The kernel drops the references of the dead child. The app texture keeps the surface alive until the frame that reaps the child. A killed app leaves the child, which ends at the exit event of its parent. |
| Mach receive port for surfaces | The app (`Receiver` in `shared_surface_mac.mm`), under a bootstrap name | The destructor of `Receiver` | Yes | Not verified: the read did not determine if the bootstrap name goes with the receive right. |
| Vulkan image memory of an instrument process on Linux, sent as a file descriptor | The instrument child (`src/runtime/instrument_process/platform/shared_surface_linux.cpp`) | The destructor of the slot. The app imports the descriptor and releases its image after a fence wait. | No name exists | The kernel closes the descriptors of the dead process. |
| Stream discovery record and viewer private folder | The script, and the viewer process | The close of each | Yes | The record stays until the next stream list. The next viewer start removes the folder of a dead viewer. |

### Objects in One Process

<!-- by hand: The owners in each row and the platform drivers control resource release. The last column tracks remaining work after a process dies. -->
| Object | Owner | Release | Orderly End | Left by a Killed Process |
|---|---|---|---|---|
| Window renderer on Metal: device, command queue, layer, textures, shared events, capture buffers (`src/runtime/renderer/platform/metal_renderer_mac.mm`) | The frame thread | The renderer releases textures after the draw. Metal retains them until the command buffer completes. Shutdown waits for the last submission. | Yes | Each object and each command buffer in flight goes to the driver. |
| Imported tensor allocation | The tensor bridge and the window renderer | The renderer takes the release after the draw. Metal retains the buffer through completion. Vulkan waits for a later fence or an idle device. | Yes | The script owns its original allocation. |
| Scene backend on Metal (`src/compute/gfx/metal_backend.mm`) | The frame thread | A release list by completed serial. The destructor waits for the last command buffer. | Yes | The same |
| Instrument surface textures in the app | `MetalSession` or `VulkanSession` | The destructor, with no wait on Metal | Yes | The same |
| Producer runtime in a script (`src/compute/producer/`) | The script owns the device, queue, backend and imported buffers. | `caliper_producer_destroy` retires the backend. On Metal a completion handler releases the objects. If the marker fails, the process retains them until exit. On CUDA the destructor waits for the work to finish. | Yes | The driver owns the remaining objects. |
| Shared Metal buffer of Caliper Py (`sdk/python/src/shared_buffer.cpp`) | The script process | The capsule deleter. The device stays for the life of the process. | Yes | The same |
| Window renderer on Vulkan for Linux (`src/runtime/renderer/platform/linux_vulkan.cpp`) | The frame thread | `vkDeviceWaitIdle` at shutdown, and a release list by completed serial. The next texture of the same size takes the [objects that CUDA shares](platform-and-memory.md#memory-of-released-textures). | Yes | The same. On a failed wait the code keeps the objects until process exit. |
| Vulkan instance on Linux (`src/compute/gfx/vulkan_device.cpp`) | The process | None. The next device uses the instance again. | No. The instance stays until the process ends. | The same |
| Window renderer on Vulkan for Windows (`src/runtime/renderer/platform/vulkan_renderer_win.cpp`) | The frame thread | The renderer releases textures after the fence of the last frame or the wait for an idle device. | Yes | The same |
| CUDA host storage of a script (`src/compute/device/cuda/cuda_storage.cpp`) | The script process | A retire queue that the next allocation or the close empties. A failed dispose keeps the pages. | Yes | The driver frees the registered memory of the dead process. |
| CUDA kernels of a script (`src/compute/device/cuda/cuda_kernels.cpp`) | The script process | The owner waits for a pending launch. It releases the stream and events at queue destruction. The last module reference retains the queue and unloads the module if it can make the context current. | Yes | The driver frees the context. The code cache and the loaded module have separate lifetimes. |
| Instrument child renderer | The instrument child | `canvas_shutdown`. A fault calls `_exit` and runs no destructor. | Yes | Each object goes to the driver. |

Three facts of these tables bear on memory that no living process owns. A process with a window that ends by SIGKILL leaves its drawable surfaces to WindowServer and the driver, and no code of Caliper can release them after that. A killed script leaves no shared memory after its viewer has let the last frames go, because the segments have no name. The objects of one process alone, such as Metal buffers, textures and command buffers, go back to the kernel at the end of the process, also after a kill.

### First Step of a Process End

A process that gets SIGKILL as the first step runs no release of its own. The table gives the first step that each owner sends today, and what the process does with it.

<!-- by hand: No declaration states the first step of each owner and the reaction of the process. -->
| Process | First Step of the Owner | Reaction of the Process |
|---|---|---|
| Managed run script | The stop action at the checkpoint of the script, then SIGTERM, then SIGKILL (`src/core/runner/model_runner.cpp`) | On POSIX, Caliper Py handles SIGTERM when the main thread opens a route and the script uses the default signal action. The interpreter runs the exit handler that closes the routes. |
| Managed run script at the close of the app | The same stop action as `run.stop` | The same |
| Instrument process, page close | A half close of the frame socket (`src/runtime/instrument_process/platform/surface_mac.mm`) | The child leaves its loop and runs its cleanup. |
| Instrument process, `app.stop_instrument` | A half close of the frame socket | The child runs its cleanup. A separate stop during cleanup kills a child that still runs. |
| Viewer process that Caliper Py starts | None. `sdk/python/caliper/live.py` starts the viewer in its own session and never ends it. | The viewer turns SIGTERM and SIGINT into a close of its window. |
| Caliper App | SIGTERM sets a stop flag, and the frame loop then runs the quit path (`src/app/main.cpp`, `src/app/application/frame_loop.cpp`). | A SIGTERM before the handler is installed gets the default action. |
| Agent process | The close of its input, then SIGTERM, then SIGKILL | Outside this repository |
| Settings, login shell and CLI probes, feature and demo installers | The worker sends SIGTERM to the process group and collects the exit status. | The owner uses the subprocess grace period before it forces a stop. |
| Processes in acceptance tests | The driver sends SIGTERM to a child and waits for its exit. For a surviving descendant, it registers a kernel exit watch first. | The quarantine test sends SIGKILL to cause the crash that it checks. A hidden app still has a window and a layer. |

### Signal Handlers

`set_signal_handler` in `src/core/platform/signal_handler.h` installs each stop handler of the product: `caliper serve`, the frame loops of Caliper App and `caliper shot --api`, the headless mode of `caliper-viewer`, and `caliper-acp-harness`. New code installs a handler function through it and not with `std::signal`. The signal then has the same action as after `std::signal` on macOS and on Linux with glibc. The function returns the complete earlier action, and `restore_signal_action` puts that action back. Code that needs other flags calls `sigaction` itself, as the crash guard does (`src/core/platform/crash_guard_posix.cpp`).

The reason is ThreadSanitizer on macOS. Its runtime holds a signal back while the thread is inside the runtime, but only for a handler that `sigaction` installs. A handler that `std::signal` installs runs at once, also when its thread holds a lock of the runtime. An atomic operation in the handler then waits for that lock on the same thread, and the process does not end. A build without ThreadSanitizer does not have this lock.

A handler function does only work that is safe in a signal handler. Each atomic object that it uses has a `static_assert` that the object is always lock-free. A handler that calls a function which can change `errno` puts the earlier value back.

### Autorelease Pools

The Metal renderer opens a pool in `new_frame_with_input`, in `render` and in the canvas calls. The scene backend opens one in each submit. The frame loop of `src/app/application/frame_loop.cpp` opens no pool around the frame body. The update calls of a live stream (`colormap_compute_from`, `blit_u8_from`, `order_after_producer`), the texture and buffer calls of the scene backend, and the texture of an instrument surface make autoreleased Metal objects outside these pools. The read did not determine if an outer pool exists above the frame loop.
