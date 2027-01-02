---
kind: reference
figure: none
---

# Caliper Viewer

Caliper App and Caliper Viewer (`caliper-viewer`) attach to a live session or a stream and show its views, with the options, states, and displays below.

## Options

`caliper-viewer` takes these options. An attach that fails ends with exit status 2.

<!-- by hand: The viewer options are literals in usage() in src/runtime/live/viewer_main.mm. -->
| Option | Effect |
|---|---|
| `--session <token>` | Attach to this session of the data folder at once |
| `--url <link|->` | Attach to a [network stream](stream-links.md#stream-attachment). With `--url -`, the viewer reads the link from the first line of standard input. With `--url <link>`, each user of the computer can read the link in the command arguments. |
| `--data-dir <root>` | Data folder of the script, `$CALIPER_DATA_DIR` by default, then the app-data folder |
| `--exit-after <seconds>` | Close the window after the specified number of seconds |
| `--stats` | Print a stats line to stderr each 2 s. The line includes fps, updates, dropped counts, renderer statistics, memory use, and the timing data below. See [Copy Counters and Frame Statistics](../instruments/rendering.md#copy-counters-and-frame-statistics). |
| `--size <w>x<h>` | Window size in points, 1280x800 by default |
| `--latency-log <file>` | Write each shared-memory latency sample as `t_ns lat_ms` on one line. This option also sets `--stats`. |
| `--headless` | Use an offscreen canvas and no window, for CI and tests. It needs `--session` or `--url`, and prints one `received` line for each view when it exits |
| `--dump-dir <dir>` | With `--headless`, write the pixels or values of each view to `<dir>` when its sequence number changes ([View Dump](#view-dump)) |
| `--probe-file <file>` | On `SIGUSR1`, the viewer reads one mouse action per line from the file (`move x y` or `click x y`). Coordinates are in points from the top left of the window content. |

### View Dump

`--dump-dir` writes two files for each view. One has the data: `.rgba` for pixels, or `.f32` for the values of a series or a histogram. The other is a `.json` file with the sequence number, the size and the name of the data file.

The name of a view is free text, thus the file name is the percent-encoding of the view name (RFC 3986). The letters `a` to `z`, the digits, `-`, `.`, `_` and `~` stay, and each other byte of the UTF-8 text, also a capital letter, is `%` with two hexadecimal digits from `0` to `9` and `A` to `F`. As a result, two views never share a file, also on a disk that ignores the case of file names. The view `block 0/MLP` has the files `block%200%2F%4D%4C%50.rgba` and `block%200%2F%4D%4C%50.json`. In Python, `urllib.parse.unquote` gives the view name back.

## Session List

The Sessions section of Caliper App and the "Live sessions" window of Caliper Viewer list the sessions and relist them each second. The app lists the newest first, with the script, the PID, the start time (clock time and how long ago), the state and the view names of each. The viewer window shows the script, the PID, the start time, the number of views, the state and an **Attach** button. The app also lists the streams of this computer with the state `stream`, as [Network Streams](stream-links.md#stream-listing) shows. A row that cannot attach is faint in the app, and **Attach** is off with the reason beside it.

<!-- BEGIN checked native_tables session states -->
| Session State | Meaning and Attachment |
|---|---|
| `Running` | The list shows `running` when the script runs without a viewer. You can attach. |
| `Viewed` | Another viewer holds the session. The list shows `viewed by <pid>` when a process ID exists, or `viewed` otherwise. You cannot attach. |
| `Incompatible` | The label protocol v`N` gives the protocol version of the incompatible session. You cannot attach. |
<!-- END checked native_tables session states -->

The app shows `attached` for a session that it already uses. Press Enter to open its live page without a new attachment. The label `stream` means that a script on this computer listens for a connection. You can attach to that stream.

## Display

### Live Page

The live page of Caliper App has four parts.

<!-- by hand: CaliperApp::draw_live_page in src/app/application/live.cpp combines the bars, controls from live_controls.cpp and views from live_panel_store.cpp, live_panel_grid.cpp, live_panel_chrome.cpp, live_plots.cpp, live_images.cpp, live_scene_panel.cpp and live_views_draw.cpp. -->
| Part | Shows |
|---|---|
| Page bar | **Home**, **Detach** and the script name |
| Run bar | For a stream only: run state, Pause or Resume, Step, parameters and actions |
| Views | One window for each view on a grid |
| Status bar | Backend and GPU, state of the session, pid of the script, number of views, frame rate, and session timing |

The state in the status bar is a filled, breathing diamond and `live` while the script runs. It is `waiting for the script to answer` before that, or `waiting for the session to start` for a stream. After the script stops, it is an outlined diamond and `SESSION ENDED`, or `SESSION LOST` if a local script stopped without a close. The grid fills the page and lays itself out again when the page narrows. The layout of the windows that you move, resize or dock is kept in `imgui.ini`.

For a named script, the window title is `Caliper App - <script> (pid <pid>)`. A stream can supply a session name or address in place of the script name. The app adds ` - session ended` or ` - session lost` after the script stops. The page draws at up to 60 fps, as Caliper Viewer does, for each display refresh rate.

The Event Log on the landing screen logs `attached`, `session ended`, `session lost` and `detached` with the script and its pid. It logs `attach failed` with the reason when another viewer holds the session, the session closed, or its protocol mismatches. Attach also fails if the renderer has no device, or on Linux if Vulkan and CUDA devices differ or CUDA stream setup fails.

### Status Window

The window title of Caliper Viewer is `Caliper Viewer: <script> (<pid>)` while attached, with ` - waiting`, ` - session ended` or ` - session lost` added when that applies. For a stream that has no session yet, the addition is ` - starting`. If the script name is empty, the title uses the session name. One window for each view shows the live data. A status window in the bottom-right corner has these lines.

<!-- by hand: The draw code of the window holds the lines and their texts. -->
| Line | Content |
|---|---|
| Header | Script, pid and session token |
| State | "running", "waiting for the script to answer", "SESSION ENDED: the script is gone; showing the last frames received", or "SESSION LOST: The script stopped unexpectedly. The last received frames stay." For a stream, the text of the wait is "waiting for the session to start" |
| Frames | Frame count, fps and number of views |
| Counters | Updates applied, snapshots skipped because a newer one came first, and refused updates |
| Session timing | Step-to-screen median and p95 for shared memory, or round-trip time for a network stream |
| Per view | Name, kind, last sequence number, shared-memory latency, `dropped@client` and the error of a refused update |
| Controls | For a stream: the run bar and the details of the selection |
| Buttons | **Detach** and **Pause** or **Resume** |

For shared memory, `dropped@client` includes producer drops due to busy slots. For a network stream, it can count gaps in producer sequence numbers. The **Pause** button freezes the display only. During a display pause, the local viewer can skip the snapshot poll while the producer continues. To hold the training loop, use Pause in the run bar.

### Session Timing

For a shared-memory session, the app status bar shows the last second's median step-to-screen latency. Caliper Viewer reports a median, p95, and maximum for each `--stats` interval.

For a network stream, the app status bar and the viewer status window show the latest round-trip time (RTT). The viewer's `--stats` line reports it as `rtt_ms`. On each connection, the value first appears after a PONG with the PING's nonce. The viewer sends a PING every 20 seconds after WELCOME, even during data transfer.

The viewer measures from the time PING leaves the output queue to the matching PONG. It uses its monotonic clock. This application measurement includes time at both endpoints and in the SSH tunnel when one is in use. If the viewer connects to a hub, the hub answers the probe. The viewer hides the RTT when the producer session ends, even if the hub stays connected. See [RFC 2681, Section 2.6](https://www.rfc-editor.org/rfc/rfc2681.html#section-2.6).

### View Windows

Each view has its own window on a grid that fills the page. The windows come in the order in which the views appear. The grid lays itself out again when the page changes size or when a view is added. It gives each view at least 340 by 240 points when the page has room. A window that you move, resize or dock keeps its place and size, also when the script sends another kind of data under the same name.

The header of a window shows the name of the view on the left and a short summary on the right. The summaries are `64×32  -0.53 … 0.57` for a heatmap, `64 points  2-D  values` for points, `457 steps  last 0.0263` for a series and `32 bins  -0.53 … 0.57  n 2048` for a histogram. The header also has tools: `pause` for all views, `log` for a series or a histogram, `follow` for a series and `rotate` for 3-D points. A dot shows the state of the stream. It is bronze while the stream is live and the view has data, an outline while the view waits for its first data, and grey after the script stops.

With `CALIPER_VIEWS_DEBUG=1`, a line under each header also shows the diagnostics of the view. The line shows the size, renderer path, sequence number, update count and the drop count for that view in the viewer. For shared memory, it also shows the step-to-screen latency.

<!-- by hand: The comment on CALIPER_NET_KIND_POINTS in sdk/c/include/caliper/live_net.h lists the point dimensions. -->
| View | Display | Input | Hover |
|---|---|---|---|
| Heatmap | Fills its plot area, with a colorbar beside it | Drag pans, wheel zooms, double click fits | Row, column and value |
| Image | Keeps equal aspect | Same as a heatmap | Row, column and RGBA value |
| Points, 2-D | Points on a plane | Drag pans. Wheel zooms about the cursor. | Same as 3-D |
| Points, 3-D | Points in a box with tick labels on three edges and a faint floor grid. Nearer points are larger. Points behind the target of the camera are dimmer. | Left drag orbits. Right or middle drag pans. Wheel zooms. Double click or the F key fits the default three-quarter view. `rotate` turns the view until a drag. | Index and position of the frontmost point under the cursor or the closest point within range. A label or value appears if available. Large sets can use a sample. |
| Series | A line over the append index, with the latest value printed | Drag pans, wheel zooms, double click follows, click picks, Shift-drag selects steps | Step and value |
| Histogram | Bars at the bin centers | Drag pans, wheel zooms, double click fits, click picks, Shift-drag selects bins | Bin range and count |

A heatmap and an image have axes of the source row and column indices. The axes carry the names of the dims as titles, and they follow a pan or a zoom. A heatmap cell uses nearest sampling when it covers a pixel, and thus each cell stays a cell.

The hover value of a heatmap comes from the shared slot. As a result, it can come from a newer snapshot than the pixels under the cursor. The `pause` tool reads `paused` in bronze until a click ends the pause. When the display resumes, the newest snapshot shows again.

### Scene Windows

A scene of `caliper.scene` ([Scene Calls](scene-calls.md)) reaches the app and Caliper Viewer on a stream, never through a shared-memory session. The viewer announces the `scenes` capability of [Caliper Net 3.2](../reference/wire-protocol-3-2.md), so the script lists its scenes and sends their messages. The scene window draws supported geometry batches, images, camera frustums, entity transforms, and class colors on the GPU with an orbit or planar camera. The camera frames the scene when the scene first has bounds. It frames the scene again when the scene grows past that frame or the picture changes shape, until you move the camera.

<!-- by hand: The scene handlers in live_views_scene.cpp and ui_scene_host.cpp use camera_input.h and camera_drag.h to interpret keys and pointer gestures. -->
| Input | Effect |
|---|---|
| Drag | Rotates an orbit camera or pans a planar view |
| Right, middle, alt or ctrl drag | Pans |
| Wheel | Zooms |
| F, or a double click | Frames the scene again, at the angles that the camera has |
| `Y up` and `Z up` in the header, or U | Switches the axis that the orbit keeps upright, for a 3-D scene only |
| `display` in the header | Shows or hides the scale bar, or resets the view to the `up` of the scene |

The switch changes only the camera, and the script is told nothing. A third segment shows the own axis of the scene when it is neither y nor z. The scale bar in the bottom-right corner of the picture reads a round length in the `units` of the scene, such as "0.5 m at target". In 3-D it holds at the target of the orbit, the center of the picture. The window keeps its mode and its scale bar option when the scene goes and comes back.

The header says how many entities hold batches, how many items they hold (points, line segments and triangles), the bytes that the latest updates copied and the GPU time of the latest frame, for example `4 entities  3,242 items  copied 64.5 KB  gpu 0.21 ms`. Each array arrives as bytes on the stream and is copied once into a GPU buffer, and thus the header says `copied`. The drawing reads that buffer in place. The viewer supports arrows and boxes. A notice can identify unsupported scene parts. The scene is drawn again only when the scene, the camera or the size of the window changes.

A viewer that attaches late receives the state of the scene: its static items and the newest batch of each other entity part that the script still holds. Pause holds the messages of a scene until Resume, and the scene then shows the newest state.

## Stream Controls

### View Pickers

A view of a stream can offer more than it draws by default. It can have several sources, such as the layers of a model. It can also have dimensions that its kind does not draw, such as the heads of an attention map ([Data Views](../reference/data-view-messages.md#data-views)). In the app and in Caliper Viewer, such a view has a picker under its header, as in Caliper Web. The picker has a menu of the sources when the view has several. It has a menu for each dimension, which keeps the dimension (`all`), reduces it (`mean`, `sum`, `max`, `min` or `norm`), or picks one index. A field of more than 256 positions uses the index pick.

A heatmap that keeps three dimensions shows the first one as a mosaic of tiles. A view with nothing to choose has no picker. A choice goes to the script at once. The script calculates the new data view on its device, and only the result travels. The menus then show the data view that the script resolved, and thus a choice that the script refused or clamped returns to what the script shows. A shared-memory session offers no choices.

### Run Bar

A script on Caliper Net wire protocol version 3.1 can take controls from its viewers. It calls a checkpoint one time for each training step with `caliper.step()`. It can register parameters and actions, and it can declare which axes of its views index the same items, such as the samples of a test set ([Controls](../reference/run-control-messages.md#controls) and [Item Spaces](../reference/linked-selection-messages.md#item-spaces)). The live page of the app and Caliper Viewer show these for a stream. A shared-memory session has no channel back to the script, and thus its page has no run bar.

The run bar is under the page bar and above the views.

<!-- by hand: The functions draw_run_bar, run_state_text, draw_param and draw_action in src/runtime/live/live_controls.cpp determine the controls, states and messages. -->
| Part | Shows and does |
|---|---|
| Run state | `running`, `Waiting for data before pause.`, `paused at step N`, `stepping, N left`, `finished at step N` or `no checkpoint yet` |
| Pause, Resume | Pause holds the training loop at its next checkpoint. Resume releases it, or cancels a pause that still waits for its checkpoint |
| Step | Runs one step and pauses again |
| Parameters | One control for each registered parameter, by its type |
| Actions | One button for each registered action, then `queued` or `running`, and the result for 15 s after it ends, or `FAILED:` and the reason |
| Right edge | The last refused request and its reason for 10 s, or the reason why the controls are off |

The script sends state changes and periodic reports during a run. For a paused or finished run, the bar shows the step if the script supplies one. A parameter with a number or an integer with a range is a slider, on a log scale if the script asks for one, with a field beside it that shows and takes the exact value. A numeric parameter without a range or a text parameter is a field, a boolean is a box and a choice is a menu.

A value that you set shows at once with the mark `pending`. Before the first checkpoint, the script can accept a value immediately. During a run it applies a pending value at a checkpoint. The viewer clears the local edit when a newer `CONTROLS` revision arrives after the reply and no unsent edit remains. The mark stays if the script still reports a pending value. A value out of range comes back clamped. A refused value returns to the value of the script, with the reason at the right edge. While a request is active, the viewer can combine slider edits at 30 updates per second. With no active request, it can send a change immediately. It can omit the final update if the value did not change.

The page logs each change to standard error, one `[live]` line each, in Caliper Viewer as well as in the app:

<!-- output: Caliper App and Caliper Viewer live run diagnostics. -->
```text
[live] run paused at step 165
[live] param lr = 0.02
[live] save: saved at step 165
[live] controls off: the server does not let this viewer control (a hub needs --allow-control)
```

In Caliper Viewer, the same run bar and details are in the status window, in the style of ImGui.

### Selection

Shift-drag across a view to select. A selection is rows of a heatmap or an image, a range of steps of a series, or the points inside the lasso of an embedding. When the selected axis indexes an item space, the viewer sends the selection to the script with the item ids. The script shares it with all viewers of the session.

Each view whose axis indexes the same space then shows the selection. The selected points show over the dimmed rest, with their count. The selected rows or columns of a heatmap or an image have a bronze outline, in each cell of a mosaic. A series has markers on the selected steps. Thus a selection of units in one weight matrix marks the same units in the next matrix and in an embedding of them. A selection is not a control, and every viewer can select, with or without `--allow-control`.

When the script gives details for the space, such as a few fields of each selected sample, a Selection pane opens at the right of the page. It has one row for each selected item, for the first 32, under the name of the item space. It closes when the selection is clear. If the details failed, the pane gives the reason.

## Session End

The viewer keeps its last frames on the screen when the script stops. In Caliper Viewer, the title gets "session ended", and the status window shows "SESSION ENDED" until you detach or close it. Caliper App shows `SESSION ENDED` in the status bar of its live page and `session ended` in its title. It also logs a `session ended` row in the Event Log.

A local script that stops without a close, for example after a crash or a kill, is a lost session. The viewer and the app then say `lost` in place of `ended` in each of these places, and the app adds that the script stopped unexpectedly. The last frames stay in both cases. A network stream that loses its script without a stated end keeps its last frames and waits for the script.

The app stays attached to the ended session on any page until you detach or attach a different session. Then the landing command bar shows an outlined diamond and `Session ended` or `Session lost` beside the script. The `live:` sources of the session keep their last data, and thus a blueprint over them shows the last values of the run.

## Security

The run bar shows the run state, the parameters and the actions to all viewers. It changes them only when all of these conditions are true. If one is not true, all controls are off and the bar gives the reason:

- The server lets this viewer control. The `caliper.serve()` of a script does, unless it refuses controls. A hub does only when it starts with `--allow-control`, either as `caliper serve --allow-control` or as the `--api` stream of the app with `--allow-control`. The viewer also needs a link with the [right to control](stream-links.md#rights-of-a-link).
- The script takes controls, because it announced them.
- The script does not refuse controls. `caliper.serve(control=False)` refuses them, also through a hub that allows control. The other scripts of that hub keep their own setting.
- The session is live. The controls of an ended session stay visible and are off.

Before the first checkpoint of the script, Pause, Step and the actions are off with `the script has called no checkpoint yet`. A parameter can already change, and the script reads it at once. The stream also carries view data, events and program requests.
