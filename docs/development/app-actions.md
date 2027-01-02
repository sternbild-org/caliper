# App Actions

Caliper App receives input from the window and from [Caliper API](../agents/http-api.md).
The window uses the `ui` origin for a person's actions. A request from another client keeps its own origin.
The [command table](command-addition.md) sets the approval requirements.
An agent can request a command only if its row permits agents.
The [browser session](../agents/http-api.md#browser-session) has a separate list of permitted commands.

## Window Actions

The files in this table are in `src/app/application/` unless the row gives another path.
The last column names the callers of the command.
A direct action has no command for clients to call.
The table names the operation that needs a command in that case.

<!-- by hand: No declaration maps each window action to its state change and its callers. -->
| Action | Place of State Change | Command or Direct Operation | Callers |
|---|---|---|---|
| Launch from a row, Enter or the command line | `instruments.cpp`, `launch_from_landing` and `launch_instrument` | `app.launch` by manifest ID in an open session. Direct launch before a session. | Window. Caliper API and agents use the command. |
| Automatic launch at startup | `application.cpp`, `initialize`, and `instruments.cpp`, `note_blueprint_instruments` | Direct launch by index for ordinary instruments. Demo instruments use the Home action after the feature check. | Window |
| Launch through the instrument route | `src/app/api/api_server.cpp`, `Route::Launch` | `app.launch`. The app opens a session first if none is open. | Caliper API and agents |
| Restart a quarantined library | `instruments.cpp`, `restart_instrument` | Direct unload and restart | Window |
| Stop a library instrument | `instruments.cpp` and `frame_loop.cpp` call `request_instrument_stop` in `src/app/builder/app_session.cpp`, which calls `loader_->stop_process` in `workspace.cpp` | `app.stop_instrument` in a builder session. Direct stop without the builder or if session open fails. | Window, Caliper API and agents |
| Open a saved instrument or select its tab | `instruments.cpp`, `request_blueprint_open`, and `frame_loop.cpp` calls `BlueprintPage::finish_tab_input` in `src/app/builder/blueprint_page.cpp` | `instrument.open` | Window, Caliper API and agents |
| Press a tab or answer the question about unsaved changes in the browser page | `blueprint_page.cpp`, `open_tab`, and `save_prompt.cpp`, `answer`, in `src/app/builder/` | `app.open_tab` and `app.decide_save` | Browser session |
| Show the open document again | `instruments.cpp`, `show_current_blueprint` calls `open_blueprint_page` | `window.show` without a file read. Direct open from a library page. | Window |
| Open a blueprint outside the workspace | `instruments.cpp`, `launch_blueprint_instrument` calls `enter_file` | Direct page selection through the launch handler | Same callers as `app.launch` |
| New instrument | `instruments.cpp`, `new_blueprint` and `note_drops` | `blueprint.new` | Window, Caliper API and agents |
| Create, open or restore a workspace | `frame_loop.cpp` and `workspace.cpp`, `open_project_now` and `switch_workspace` | Direct workspace selection and session replacement | Window |
| Open a demo | `demos.cpp`, `launch_builtin_demo_now` | Direct workspace selection, then `instrument.open` for a saved instrument | Window or an instrument launch |
| Run or Run Again in the page bar | `frame_loop.cpp` calls `start_demo_run` in `src/app/builder/demo_open.cpp` | `window.run` for the shipped script. Other starts use `run.start`. | Window for the demo, the browser page, clients and agents for reviewed starts |
| Drop files | `instruments.cpp`, `note_drops`, then `BuilderPane::drop_files` in `src/app/builder/builder_pane.cpp` | `data.import` | Window, Caliper API and agents |
| Attach from a row, a link or a managed run | `live.cpp`, `make_room_for`, `attach_stream` and `frame_runner` | `window.attach` for a first attachment with a session. Direct replacement of the previous source. | Window and model runner |
| Show the attached run | `live.cpp`, `show_live_page` | `window.show` | Window |
| Home | `frame_loop.cpp` calls `leave_live_page`, `leave_blueprint_page` or `leave_instrument_page` after the draw | `window.home` from Live. Direct release of the blueprint or library page. | Window |
| Detach | `live.cpp`, `detach_live` | `app.detach` | Window and the browser session |

## Session Results

The run control in the page bar keeps the digest and arguments of the shipped script in memory.
The drain checks both copies of the script and the arguments before it starts a child with the shipped interpreter.
The window can reuse a compatible live run. An outside launch cannot request this start.
The public `run.start` keeps its approval requirements.

The window submits `instrument.open` with the saved instrument ID when the session is ready.
At startup, the window keeps the request until the session opens.
If the demo script expects an answer, the window reads that answer before it submits the next request.
The journal records the open. A `blueprint` event gives the command and the saved instrument ID to other clients.

A file drop uses one `data.import` job for the list of paths.
The start screen uses the open blueprint. The live page keeps a blueprint with unsaved changes.
If the drop needs a new blueprint, the window first submits `blueprint.new`.
A library page refuses the drop and keeps its windows.

The pane selects the first imported source after the job ends.
The journal records the import once. A second client can follow the job through
[command events](../reference/wire-protocol.md#command-events). Only the owner can read the result of the job.
The `app` event gives the page and attachment after the frame applies the changes.

Home from Live keeps the attachment and the workspace. F5, the current row and its link show the same live run again.
The window can also show the open blueprint without a second `instrument.open` or a file read.

The `window.attach` event records the request. The `app` event reports the resulting attachment.
The journal and the event omit the row token. For a stream link, both omit user information, the query and the fragment.

A stream can replace the current workspace. The window waits for the end of each active command job before it connects.
It reads the current jobs again after an end event or a gap in the event stream.
This check includes commands that the session accepted while the window waited.

## Local Window Requests

Only the local window can submit a private queue item. No API token, browser session or agent can submit one.
An action before a session exists stays in the window because there is no session journal or client.
This table lists the private queue items. Only `window.open_workspace`, `window.open_demo` and `window.restart` remain planned replacements for direct calls. A name in this table is a journal name.

<!-- by hand: No declaration maps each window input to its handler and its private queue item. -->
| Window Input | Handler | Private Item |
|---|---|---|
| Run or Run Again in the page bar | `frame_loop.cpp`, `start_demo_run` | `window.run` |
| Attach a run or stream | `live.cpp`, row and stream handlers | `window.attach` |
| Home | `live.cpp` and `frame_loop.cpp`, after the draw | `window.home` |
| Select a page without a file read | `instruments.cpp` and `live.cpp` | `window.show` |
| Open a workspace or demo | `workspace.cpp` and `demos.cpp` | `window.open_workspace` or `window.open_demo` |
| Restart a library | `instruments.cpp`, `restart_instrument` | `window.restart` |
| Clear finished jobs | `workspace.cpp`, Jobs tray | `window.clear_jobs` |
| Set a mode | `workspace.cpp`, `chat_pane.cpp` and `app_session.cpp` | `window.set_mode` |
| Add a rule | `approval_cards.cpp`, `SessionApprovals` | `window.add_rule` |
| Remove a rule | `workspace.cpp` and `app_session.cpp` | `window.remove_rule` |

The Jobs tray submits `window.clear_jobs` for finished command jobs. Each removed job keeps its own `removed` event.
The drain then records the request and sends a `window` event. Active jobs stay in the tray.

## Permissions

Only a person can set a [lasting permission](code-conventions.md#limits-behaviors-and-permissions).
Settings, the chat pane and the approval cards send the person's choice through the session queue.
The drain records the local action and its result without permission data.
An approval card adds the rule before it approves the request. If the save fails, the card stays open.
A command to approve one request gives no lasting permission.
If a notice or a rule changed before the drain reads the action, the action changes nothing. Its result is `permissions.changed`.

`chat.get` reports the side chat mode in `header.caliper_mode`.
The command table gives no read access to the saved rules or the mode for MCP clients.
Other clients receive a `window` event only when a mode or a rule in force changes. A restriction holds at once, also when the app cannot save it.
The event carries only the event envelope and the command name `window.permissions`.
It omits the mode, agent, rule, command arguments and file path.
