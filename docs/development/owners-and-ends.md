# Owners and Ends

This page lists each thing in Caliper that lives for a time and then ends: each session, job, worker, run, stream, connection, child process and GPU object. For each thing it gives the owner, the statement that ends it, and each place where a side still concludes the end from a loss or from time. [State Changes and Threads](code-conventions.md#state-changes-and-threads) in Code Conventions gives the rule, and [Data Flow and Threads](data-flow-and-threads.md) gives the work of each thread.

The last column of each table is the remaining work of Teardown and Stated Ends. [One Command Path](../roadmap/plan.md#one-command-path) holds this work as its parts Close Sequence and Stated Ends. A row is complete when that column says None. The page keeps the rows and loses that column when each row is complete.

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
| Session | `AppSession` in Caliper App (`src/app/builder/app_session.cpp`), or the main function of a headless session | The `session` event with the end reason, as the last event of the session. The command `session.close` starts the close as a queue item, and the event follows the end of the last job. | Caliper App submits the command for a workspace change and for quit. Home retains the open document and the attachment. |
| Command queue | `Session` (`src/core/commands/queue.cpp`) | The queue closes admission and requests cancellation. A cancel request interrupts a workspace lock wait before commit. The drain applies replies and returns `command.shutdown` for each refused item. No step waits on the session sequence. | The form `shutdown` runs the same steps and waits between replies. It is for an owner with no frame to draw. |
| Offscreen read | The command queue and the frame thread | A read keeps its place in the queue. A program result wakes the read. The frame thread returns one answer and releases the programs of the read. | A session close refuses the read. A change of workspace or instrument cancels the read on its next turn. |
| Command job | The session sequence, through `CommandJobs` (`src/core/session/command_jobs.cpp`) | The job event with the state `done`, `failed` or `cancelled` and the field `end`: `normal`, `error`, `cancelled` for a request of a client, or `shutdown` for the close of the session | None |
| Approval | The session sequence, through `CommandRegistry` | The approval event with the state `allowed`, `denied` or `cancelled` and a reason text | None |
| Host job | `JobSystem` (`src/core/jobs/job_system.cpp`) | The job event at the return of the worker function. If the worker observes cancellation, `end` identifies the first request. A client requests `cancelled` and a session close requests `shutdown`. | None. Caliper App waits for each worker to return and joins it before it releases the instrument. |
| Job during a failed launch | `InstrumentLoader` and `JobSystem` | If `initialize` returns false, the loader requests cancellation for that instance. It calls `destroy` once after the last join. If `initialize` throws an exception, Caliper App requests the cancellation, and the instance stays for a restart or for the close of the loader. | A catalog refresh retains the old entry until the jobs end. A restart fails until then. |
| Workspace open job | `AppSession`, through a host job or its own thread | The state `ready` or `failed` of `AppSession` under its mutex. Cancel and session close interrupt the lock wait before cleanup of staged files. After `failed`, only an action of the person or a command of a client starts a new open. A frame never does. | None. |
| Command script | `AppSession` | The line `done` of the results file | None. The thread ends when the queue answers `command.shutdown`. |
| App without the builder | Caliper App | The frame thread calls the instrument hooks directly. At quit it cancels and joins host jobs before it closes the instruments. | None. This build has no session event. |
| Mouse trace | Caliper App | The frame thread closes the file at cleanup. On macOS it first removes the pressure monitor. | The trace stops at its record limit. |
| Page follow | The session | The client waits for a page change. It can also ask for an answer after a later command, and the person window after a change of tabs or ink. Cancellation or the last update without a page gives `command.shutdown`. | If the request ends without a page answer, the destructor of `PageFollow` marks the window record as closed. |
| Preview | The session | The command drain removes the preview at commit or discard and answers the caller. | A read can report that the idle period expired before the session removes the preview. |
| Metrics run of an instrument | The instrument and the store service | The instrument calls `end_run`. For an instrument process, the service thread sets `done` and returns the reply. | When the service lane closes, the thread sets the same flag for each open run. |
| Query of an instrument | The store service | For an instrument process, the service thread releases the Arrow stream after the query. The caller checks the last marker in the reply. | A disconnect or a store call of more than 10,000 ms cancels the query. An end of file alone cannot complete the Arrow stream. |
| Job result | The session | Caliper CLI, the Python agent and the instrument list in Caliper Web wait for the job event with `end`. After a gap each reader requests a snapshot. | If the list of events is empty or the job left the tray, the reader can report a lost result. |

## Workers

A worker is a thread that an object starts for its own work. The table gives each start site in product code.

<!-- by hand: The start and stop paths of the owners in each row determine how their workers end. The last column records the work that remains under Teardown and Stated Ends. -->
| Worker | Owner | End Request and Observation | End From a Loss or From Time |
|---|---|---|---|
| Scene compiler | Native graphics backends of one device (`src/runtime/draw/scene_compiler.cpp`) | The device keeps the shape and selection results until shutdown or loss. The last owner sets the stop flag under the mutex, clears the queue and wakes the worker. It joins the worker after the active call returns. | A Vulkan device loss ends requests and wakes each caller. Metal reports a compile error through the request. The last owner ends the Metal worker at shutdown. |
| Command worker | `CommandJobs` | A stop flag under the job list mutex after the last job end, then a join of the idle thread | None |
| Headless drain thread | `CommandQueue` | The closing state, then a join in the destructor | None |
| Session state writer | `SessionStateWriter` (`src/core/session/session_state.cpp`) | A closed flag, one last write, then a join | None |
| Snapshot encoder | The gateway of `AppSession` (`src/app/api/snapshot_encoder.cpp`) | A stop flag, a join, then the answer `command.shutdown` for each write that waits | None |
| Hub thread and capture encoder | `Server` (`src/app/api/api_server.cpp`) | After the close of the session: the answer of each held command that has one, a stop flag, the answer 503 for each other call that waits, then two joins | At quit, the hub writes each final HTTP reply until the socket would block. An abort can discard the rest. |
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
| Inline chat worker | `AcpWidgetAgent` (`src/app/builder/inline_chat_acp.cpp`) | A stop flag, then a join in the destructor | The join waits for the task that runs. |
| Settings probe threads | `AgentSettings` | At shutdown the frame thread requests cancellation and joins the workers. Each worker reports completion after its probe returns. | The [process limits](#runs) can end the probe before the child returns. A setup probe does not read the cancellation. Each of its commands has a limit of 10 s, and the join waits for it. |
| Demo probe threads | `DemoFeatureProbe` in `src/app/application/demos.cpp` | Cancellation can move a worker to the retired list. At shutdown the frame thread cancels and joins active and retired workers. | The [process limits](#runs) apply separately to output and exit. |
| Recent workspaces worker | `RecentUpdates` in `src/app/application/workspace.cpp` | A stop flag, then a join in the destructor | None |
| Piece thread | `UiLivePanel` (`src/runtime/interface_engine/platform/worker_native.cpp`) | A cancel of its service channel | A thread that ended is collected only when the next panel retires. The others are joined in a static destructor at process exit. |
| Parent watch of an instrument process | `ParentWatch` | The kernel reports parent exit. A normal return from the child closes the watch and joins the thread. | None |
| Instrument service lanes | `Server` (`src/runtime/instrument_process/service_server.cpp`) | A cancel and a disconnect of each lane, then a join in the destructor | A failed read ends a lane. A store call ends after 10,000 ms. |
| Query watchdog | The caller of the query (`src/core/loaders/db.cpp`) | A done flag, then a join | The watchdog interrupts a query after a time with no progress. |
| Feed provider thread | `Provider` on macOS, Linux and Windows | An explicit stop or the destructor signals the thread and joins it before Caliper App releases `FeedStore`. | On Linux, the thread waits on the stop future between samples. On macOS and Windows, it checks the stop flag. |
| Renderer trace writes | `MetalRenderer`, as a dispatch group | None | `shutdown` waits for the group with no bound. |
| Status and log workers | The instrument process | At stop the main thread wakes both workers. It joins the status worker after the last job update, then the log worker. | Both workers share one deadline for the last calls. A failed exchange closes both sockets. |
| MNIST training | The instrument or the presentation | The instrument checks for cancellation and ends its metrics run when the job returns. The presentation joins its worker after `train_done`. | None. |

## Runs

<!-- by hand: No declaration states the owner and the end of each run and process. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Managed run | `ModelRunner` | The kernel supplies the exit status. The final run event states `exited` or `failed` and gives the reason in `end`. | A start fails after 120 s without a link file. |
| Stop of a managed run | `ModelRunner` | With an open connection and a positive interval, the runner requests a stop at a checkpoint. The runner thread checks for process exit and reports the result. | After a successful request the runner allows `kill_after_s` (10 s by default). Otherwise it can send SIGTERM immediately. After 2 s it can send SIGKILL. |
| Managed runs at the close of the app | The runner thread | The stop action, then the `run` event with `end` set to `shutdown` after exit | The same escalation as `run.stop`. The app draws frames until the runner publishes the last event. |
| Parent watch in a managed run | The script process (`sdk/python/caliper/_managed.py`) | None | The script polls the parent process each 0.5 s and then exits with no BYE. Each viewer sees a loss. |
| Attached run on a direct stream | The script | BYE states the reason. Close drains output, and abort permits loss. | A killed script sends nothing. The viewer keeps its last frame. |
| Attached run through a hub | The producer | The hub records the BYE reason. A viewer with `session_ends` receives that reason or `lost` for a disconnect without BYE. | A viewer without this capability can read only `live` and `ended`. |
| Attached run through shared memory | The script, through `caliper_live_client_close` (`src/compute/live/live_client.cpp`) | The closed state in the control segment, and then the end of the connection. It has no reason. | The kernel ends the connection of a killed script. The viewer finds no closed state and reports the loss. The last frame stays available. |
| Loader process | The loader call (`src/core/loaders/python_loader.cpp`) | The exit status after completion, a cancel request or the time limit of the reader | Cancellation interrupts the pipe and exit waits. The worker stops the process group before it discards private output. A script can also change files outside its output folder. Caliper cannot undo those changes. |
| Agent process | `AcpClient` | The event `exited` with the exit code or the signal | A turn with no message for 30 s gets the state `stalled`. The stop waits at most 1,000 ms, sends SIGTERM, and sends SIGKILL after 3,000 ms. |
| Instrument process | `InstrumentLoader`, through `MetalSession` or `VulkanSession` (`src/runtime/instrument_process/`) | The half close of the frame socket asks for the cleanup. The status `Quarantined` with a text gives the exit status. | The frame polls the exit status. The child ends at the exit event of its parent, which is a statement of the kernel. The app waits for the cleanup of the child with no bound at quit. |
| Settings probe and feature install | The settings worker | The worker reads both pipes, then waits for exit. Cancellation or expiry requests termination. | The probe uses the configured silence limit. Its exit wait allows at most 5 s. An install allows 30 minutes for output and 5 s for exit. |
| Demo probe process | The demo probe worker | The worker reads standard output, then waits for exit. Cancellation or expiry requests termination. | The worker allows 8 s for output and 2 s for exit. |
| MNIST viewer | The command-line trainer | On macOS the trainer checks for viewer exit with `waitpid`. It can close its session while the viewer stays open. | The wait for a viewer to attach can expire. |
| CMake, uv and demo tools | The caller of the POSIX tool runner | The caller reads the output and waits for the kernel to return the status of that child. A demo cancellation can stop the process group. | Output can end before the child exits. Without the child status, the step fails. |
| Checkpoint request for a fork | `ModelRunner` | The runner thread waits for the parent to return a checkpoint. Stop can withdraw the request. No product path sends this request today. The command `run.fork` refuses a fork, and a demo fork starts from a kept checkpoint. | Parent exit or expiry of the start limit fails the pending fork. |
| Hosted interpretation | The hosted service | At close the caller waits for the active step boundary and request. The service refuses queued requests. | None. |
| Pause of a script | The controls of the script | The script waits for a control action. A managed run also checks for Stop. | Loss of the last route can release the pause. In C++ a configured grace period can also expire without a controller. |
| Python and C++ watches | `WatchHandle` | The caller removes the hooks and publications. C++ waits for callbacks on other threads. Python closes evaluations and answers pending requests with an error. | None. |
| Launch display | `AliveHost` | A stage reports its end explicitly or when its span ends. The frame thread reads the launch log. | For a network run with no producer, no retry and no reported run state, the display can infer a finished run. It needs an ended attachment or a live producer before the loss. |
| Interpretation and history | The run connection and the session | The connection records replies for the caller and removes refused subscriptions. A new run selection changes the history epoch. Each series update retains the largest step. | A read after the connection closes can return `run.not_attached` before the caller gets a reply. |

Caliper CLI sets the default action for `SIGCHLD` before it starts a subcommand. Linux can discard child status if the process inherits `SIG_IGN` for this signal. If `sigaction` fails, Caliper CLI returns 1 before it starts the command. Caliper App keeps its signal action.

## Streams

<!-- by hand: Stream lists, the control table in shared memory, StreamFile, app.detach and session events signal stream changes. The last column records the remaining work. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Stream of a run on Caliper Net | The run | A stream list without that stream, or the end of the run | The end of the run, as the table Runs gives it |
| Stream in shared memory | The script | The removal of its row from the control table | A killed script removes nothing. The end of the connection tells the viewer about the loss. |
| Stream discovery record | The script (`StreamFile` in `sdk/python/caliper/_net.py`) | The removal of the file | A reader lists a record only while its owner lives: by the owner lock on Linux, by the process ID and the start time on macOS. |
| Viewer attachment to a run | The person through `app.detach` in the app window or the browser session | The frame thread releases the views and joins the source. A `run` event states `attached` false and `end` normal. The script continues. | The network source requests BYE `normal` with 1000. The abort can discard this message. |
| Event stream of a session | The session | The `session` event. From the start of the close until the release of the session, a reader whose filter takes this event gets each job end and this event in one answer. A read after it answers `command.shutdown`. A bounded read answers at its time with the events of that moment. | None |
| Local client | The Python or C++ caller | The caller closes the client directly or at scope exit. In Python, close does not wait for the viewer. | On the viewer side, socket loss ends a pending request for admission. Without a child handle, Python can infer viewer exit from the age of its heartbeat. |
| Local device writes in C++ | `LocalShmClient` | The worker checks an event or the device stream. The destructor waits for all writes to leave the queue and joins the worker. | If the device cannot confirm completion, the client retains the inputs and the segment. |
| Network source and requests | The attachment and the network source | Cancellation releases a pending source and answers the caller. The receiver accepts only complete updates. The source can resume scans after reconnect. The final close ends outstanding requests. | Loss of readiness resets program installs and removal requests. The window title and Live page can show an end from the liveness flag alone. Activity first checks for a new connection. |
| Shared client of Caliper JS | The views and controls of the page | The last release starts a timer. A new user of the client cancels the timer. | The timer closes the client if the reference count stays at zero. |
| Single WebAssembly view | The network source of the view | The view reports an end on BYE `normal`, `cancelled`, `error` or `shutdown`. It does not reconnect. | Socket loss can stop the view. Expiry of the open, handshake or PING deadline can also stop it. |
| Local playback | The replay client | At close the client sends the ended state to its listeners. | A failed load or invalid recording sends the ended state and an error. |
| Blueprint display and input | `BlueprintPage` and `SessionConnection` | Stop cancels reads and animation. Disposal releases the mount. The input pump returns a reply to each caller. | Replacement, cancellation or an exception can give `NO_ANSWER`. A 401 or 403 answer stops the reads and releases the mount. |
| Native audio | `AudioEngine` | At the end of input the audio callback updates the transport state. At shutdown the caller stops the device before it releases the clip. | None. |
| Browser audio | `WebAudioPlayer` | The node signals `onended` or the player stops it. Disposal aborts downloads and waits for the audio context to close. | The page releases the player without a wait for disposal. |

## Connections

<!-- by hand: Each peer, server or client in the Owner column handles its own close events. The last column tracks progress on Teardown and Stated Ends. -->
| Thing | Owner | End Statement Today | End From a Loss or From Time |
|---|---|---|---|
| Caliper Net connection | Each peer owns its side (`src/protocol/net/ws_connection.cpp`) | BYE with a reason, then a close frame with a code | A close with no frame is reported as code 1006, which no peer sends. A handshake with no answer for 10 s closes with 4003. A PING with no PONG for 20 s closes with 4004. The viewer treats both as a loss and connects again. Blocked output with no progress for 60 s and a close frame with no answer for 10 s end the socket. |
| Viewer to a stream or a hub | `NetSourceImpl` | BYE `normal`, `cancelled` or `error` with its close code sets the ended state. BYE `shutdown` does not, because the owner of the stream can start again. A hub states the end of a producer in the run list. | With `session_ends`, the hub reports `lost` if no BYE arrived. The viewer keeps the last frames and waits for the producer. |
| Run connection of a managed run | `ModelRunner`, on its thread (`src/core/runner/run_connection.cpp`) | A close event with the code and the text | None. The exit of the process decides the run, and the close of the connection does not. |
| Hub at its stop | `Hub` | Close drains each peer. App quit requests abort with `shutdown`. A workspace change requests abort with `replaced` for viewers only. | An abort can lose output. The listener and producers remain active across a workspace change. |
| Caliper API request | `Server` | The HTTP answer | Only PNG capture and `page.snapshot` have a 5,000 ms frame deadline. A disconnect removes queued requests. A command that the frame took still runs. |
| Stand-in command server request | `CommandServer` | The HTTP answer | The queue answers each command. A follow ends when the socket becomes readable. |
| Stop pipe of the stand-in host | The process, through `tests/support/builder/platform/builder_host_posix.cpp` | The exit of the process. A signal handler can still write on another thread after the main loop ends, thus no thread closes the pipe. | None |
| Caliper MCP input | The MCP client | The end of the standard input | The end of the input is the stop signal of the server. The server then waits 2,000 ms for calls that run. |
| Instrument frame socket | `MetalSession` or `VulkanSession` | The half close asks the child to end | A failed read ends the child loop. |
| Instrument service socket | `Server` in `service_server.cpp` | None | A failed read or a store call past 10,000 ms ends the lane. |
| Web client connection | `SocketClient` (`sdk/js/client/socket.ts`) | BYE `normal` with 1000, or `cancelled` or `error` with 1001, sets the ended state. BYE `shutdown` or `replaced` does not. | Close codes 4000, 4001, and 4002 set the ended state without BYE. Each other close starts a new connection. |
| Browser session | `Server` (`src/app/api/api_server.cpp`) | When the browser leaves the page without a cache entry, the page requests the end. The server then revokes the tokens of the session. | The page does not wait for the reply. If the request does not arrive, the session stays until quit or a new launch code. A second use of its launch code within 60 s also ends it. |
| HTTP exchange | The transport in `src/protocol/net/ws_connection.cpp` | The transport waits for output to drain. It then closes the socket or keeps it for the owner. | The request head, the request body or a write can expire. Input on a held connection ends the exchange. |
| Control and program routes | The hub | The hub waits for a producer reply. At producer loss it answers pending requests with an error. | A request can expire. Viewer loss removes unclaimed controls and program routes. A claimed control can still reach the producer. Age or capacity can later remove the ended session. |
| C++ network pump | The C++ run in `sdk/cpp/src/run_impl.cpp` | The caller sets the stop flag and wakes the pump. It joins the pump before it closes the transports. A pump that calls close detaches itself. | The destructor requests an abort, which can discard output. |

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

<!-- by hand: The cleanup calls in src/app/application, tests/support/builder/platform/builder_host_posix.cpp, src/app/shot.cpp and embed_core.cpp determine the order and waits for each host. -->
| Path | Order Today | Waits on the Frame Thread |
|---|---|---|
| Quit (`cleanup` in `src/app/application/application.cpp`) | Chat, probes, providers, model runner, session, Caliper API, host jobs, instruments, live sources, blueprint page, services, renderer, window | The agent stop, the join of each probe, the joins of Caliper API, the join of each network source |
| Workspace change (`switch_workspace`) | Host jobs, instrument, chat, gateway, providers, model runner, blueprint page, live sources, session, host jobs, instruments, new session | The same waits without Caliper API, services and renderer. The previous session closes its files later, in the job that opens the next workspace. |
| Home or replacement of a library instrument (`leave_instrument_page`) | The jobs of this instance, then the instance | The app draws frames until the last callback returns. Other owners can still start jobs. An open that waits for cleanup reports `PENDING`. |
| Stand-in host at a signal | Queue, server, session | None. The main thread submits the close as a queue item and waits for the drain thread, which draws no frame. |
| Shot mode | Session, Caliper API, blueprint page, host jobs, instruments, services, renderer | The joins of Caliper API when enabled, the session, and host jobs. Shot mode has no chat agent, probes, or network sources. |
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
| Viewer mapping of a segment and its Metal buffer | The viewer (`src/compute/live/live_view_mapping.cpp`) | The detach of the source (`src/runtime/live/live_core.cpp`) | Yes | Nothing. The kernel unmaps the pages of a dead viewer. A living viewer keeps the mapping of a dead script until a person detaches, because the death only changes the shown state. |
| Slot claims in a stream segment | The viewer claims a slot. The script checks the claims before it writes. | The source releases its claims at close. On Linux, a device read keeps its own claim and the connection until the read ends. | Yes | The script clears the claims when the kernel closes the connection of the dead viewer. |
| Session record file and session socket | The script | The close of the client | Yes | The files stay until the next session list, or until the next script with the same token. |
| Lock on the token file of a session | The script | The close of the client | Yes | The kernel releases the lock, which proves the end of the script. |
| Drawable surfaces of a window on Metal (`src/runtime/renderer/platform/metal_renderer_mac.mm`, `src/runtime/live/viewer_main.mm`) | The window owner gives WindowServer a reference to each visible drawable. A hidden start uses an offscreen target without a `CAMetalLayer`. | The frame thread waits for the last submission, releases the layer and closes the window. | Yes | WindowServer and the driver must release their references when the connection closes. An audit found about 37,700 surfaces of dead processes. No measurement established the cause. |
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
| Producer runtime in a script (`src/compute/producer/`) | The script owns the device, queue, backend and imported buffers. | The caller releases the imports and retires the backend through `caliper_producer_destroy`. On Metal a completion handler releases retained objects. If the marker fails, the process keeps them until exit. On CUDA the destructor waits for pending work. | Yes | The driver takes the objects of the dead process. |
| Shared Metal buffer of Caliper Py (`sdk/python/src/shared_buffer.cpp`) | The script process | The capsule deleter. The device stays for the life of the process. | Yes | The same |
| Window renderer on Vulkan for Linux (`src/runtime/renderer/platform/linux_vulkan.cpp`) | The frame thread | `VulkanFrameSubmission` tracks the completed serial. `VulkanUiTextures` releases each unused image. The renderer calls `vkDeviceWaitIdle` at shutdown. The next texture of the same size takes the [objects that CUDA shares](platform-and-memory.md#memory-of-released-textures). | Yes | The same. On a failed wait the code keeps the objects until process exit. |
| Vulkan instance on Linux (`src/compute/gfx/vulkan_device.cpp`) | The process | None. The next device uses the instance again. | No. The instance stays until the process ends. | The same |
| Window renderer on Vulkan for Windows (`src/runtime/renderer/platform/vulkan_renderer_win.cpp`) | The frame thread | The renderer releases textures after the fence of the last frame or the wait for an idle device. | Yes | The same |
| CUDA host storage of a script (`src/compute/device/cuda/cuda_storage.cpp`) | The script process | A retire queue that the next allocation or the close empties. A failed dispose keeps the pages. | Yes | The driver frees the registered memory of the dead process. |
| CUDA kernels of a script (`src/compute/device/cuda/cuda_kernels.cpp`) | The script process | The destructor waits for a pending launch. Each module retains the queue. The last module owner unloads the module if it can make the context current. The last queue owner needs the same condition to destroy the stream and events. The code cache has a separate lifetime. | Yes | The driver frees the context of the dead process. |
| Instrument child renderer | The instrument child | `canvas_shutdown`. A fault calls `_exit` and runs no destructor. | Yes | Each object goes to the driver. |

Three facts of these tables bear on memory that no living process owns. A process with a window that ends by SIGKILL leaves its drawable surfaces to WindowServer and the driver, and no code of Caliper can release them after that. A killed script leaves no shared memory after its viewer has let the last frames go, because the segments have no name. The objects of one process alone, such as Metal buffers, textures and command buffers, go back to the kernel at the end of the process, also after a kill.

### First Step of a Process End

A process that gets SIGKILL as the first step runs no release of its own. The table gives the first step that each owner sends today, and what the process does with it.

<!-- by hand: No declaration states the first step of each owner and the reaction of the process. -->
| Process | First Step of the Owner | Reaction of the Process |
|---|---|---|
| Managed run script | The stop action at the checkpoint of the script, then SIGTERM, then SIGKILL (`src/core/runner/model_runner.cpp`) | On POSIX, Caliper Py handles SIGTERM if the main thread opens a route with the default SIGTERM action. For the conditions of the drain and status 143, see [Signal Handlers](#signal-handlers). |
| Managed run script at the close of the app | The same stop action as `run.stop` | The same |
| Instrument process, page close | A half close of the frame socket (`src/runtime/instrument_process/platform/surface_mac.mm`) | The child leaves its loop and runs its cleanup. |
| Instrument process, `app.stop_instrument` | A half close of the frame socket | The child runs its cleanup. A separate stop during cleanup kills a child that still runs. |
| Viewer process that Caliper Py starts | None. `sdk/python/caliper/live.py` starts the viewer in its own session and never ends it. | The viewer turns SIGTERM and SIGINT into a close of its window. |
| Caliper App | SIGTERM sets a stop flag, and the frame loop then runs the quit path (`src/app/main.cpp`, `src/app/application/frame_loop.cpp`). | A SIGTERM before the handler is installed gets the default action. |
| Agent process | The close of its input, then SIGTERM, then SIGKILL | Outside this repository |
| Settings, login shell and CLI probes, feature and demo installers | The worker sends SIGTERM to the process group and collects the exit status. | The owner uses the subprocess grace period before it forces a stop. |
| Processes in acceptance tests | The driver sends SIGTERM to a child and waits for its exit. For a surviving descendant, it registers a kernel exit watch first. | The quarantine test sends SIGKILL to cause the crash that it checks. A hidden app still has a window and a layer. |

### Signal Handlers

On POSIX, Caliper Py installs its SIGTERM handler when the main thread opens a route with the default SIGTERM action. Only the main thread can install Python signal handlers.

Before a network drain on that thread, Caliper Py checks SIGTERM, SIGINT and the event loop. SIGTERM must still have the handler of Caliper Py. SIGINT must have `SIG_DFL`, `SIG_IGN` or `default_int_handler`. A result of `None` from `signal.getsignal` for either signal indicates a handler outside Python. If either check fails or an event loop runs on the thread, the drain leaves the handlers, wakeup descriptor and loop intact. The sender then uses its usual write rule.

Other signals keep their handlers and do not prevent the wait for a signal. For example, a PyTorch `DataLoader` with a worker process installs a SIGCHLD handler.

When Caliper Py handles the signals, the main thread waits for a signal or the end of the network thread. SIGTERM ends the drain, closes the routes and gives status 143, also at interpreter exit or after a second SIGTERM. The call to `caliper.close()` does not return normally. With the Python default handler, SIGINT ends the drain and raises `KeyboardInterrupt`.

Python ignores `SystemExit` in an exit hook. If SIGTERM first arrives in the exit hook of Caliper Py, the hook completes cleanup and flushes standard output and standard error. It then calls `os._exit` to set the status. Exit hooks that the script registered before `import caliper` do not run. One example is the hook that `multiprocessing` uses to stop daemon child processes. Other open files lose buffered data.

For this wait, Caliper Py installs a temporary wakeup descriptor and passes each signal byte to the previous descriptor, if present. It restores the previous descriptor on success and on error. If the script closed that descriptor, Caliper Py disables signal writes before it closes the temporary descriptor. During the exchange, a signal on another thread can send its byte to the other descriptor. The script can lose that byte. Python does not report the previous value of `warn_on_full_buffer`, thus Caliper Py restores the descriptor with the Python default.

`set_signal_handler` in `src/core/platform/signal_handler.h` installs each stop handler of the product: `caliper serve`, the frame loops of Caliper App and `caliper shot --api`, the headless mode of `caliper-viewer`, and `caliper-acp-harness`. New code installs a handler function through it and not with `std::signal`. The signal then has the same action as after `std::signal` on macOS and on Linux with glibc. The function returns the complete earlier action, and `restore_signal_action` puts that action back. Code that needs other flags calls `sigaction` itself, as the crash guard does (`src/core/platform/crash_guard_posix.cpp`).

The reason is ThreadSanitizer on macOS. Its runtime holds a signal back while the thread is inside the runtime, but only for a handler that `sigaction` installs. A handler that `std::signal` installs runs at once, also when its thread holds a lock of the runtime. An atomic operation in the handler then waits for that lock on the same thread, and the process does not end. A build without ThreadSanitizer does not have this lock.

A handler function does only work that is safe in a signal handler. Each atomic object that it uses has a `static_assert` that the object is always lock-free. A handler that calls a function which can change `errno` puts the earlier value back.

### Autorelease Pools

The Metal renderer opens a pool in `new_frame_with_input`, in `render` and in the canvas calls. The scene backend opens one in each submit. The frame loop of `src/app/application/frame_loop.cpp` opens no pool around the frame body. The update calls of a live stream (`colormap_compute_from`, `blit_u8_from`, `order_after_producer`), the texture and buffer calls of the scene backend, and the texture of an instrument surface make autoreleased Metal objects outside these pools. The read did not determine if an outer pool exists above the frame loop.
