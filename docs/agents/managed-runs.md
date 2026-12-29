# Managed Runs

An agent that uses Caliper MCP (`caliper-mcp`) can start a Python script in the workspace, watch it, and stop it. It needs no terminal and no helper script. The model runner of Caliper App starts each script as a child process, called a managed run. Five tools give the agent this control. [Run Control and Events](run-control-and-events.md) describes the tools that act on a run.

## Runs Panel

The Runs panel is hidden. It has no button and no shortcut, and nothing in the app opens it.

Caliper App opens the built-in demo with no run. When you select **Run** in the page bar, the app starts the run of the unchanged demo with no review card. While a run that the app started is live, **Stop** is in the same place, in the app window and in the page of **Open in browser**. It sends `run.stop`, also for a run that an agent started.

The page of **Open in browser** has **Run** and **Run Again** also. They start the same script with the same arguments as the control of the app window, but they send `run.start`. Thus the page shows a review card, and the run starts after you approve it there.

A script that you started yourself has no **Stop**, because you stop that script. After a run ends, the control shows **Run Again**. An agent starts a run with `run.start`, and that run needs a review. When a run needs [review](#review-cards), the approval tray shows its card. Use `run.list` to list the runs.

## Tools

Each command maps to one Caliper MCP tool with the first dot of its name replaced by `_`, such as `run_start`. The commands run on the frame thread of the app. A command never waits for a child process. After any required approval, `run.start` returns the state `starting`. The runner completes startup in the background.

[Run Control and Managed Run Commands](../reference/mcp-commands.md#run-control-and-managed-run-commands) lists the arguments, and [Tools](mcp-server.md#tools) says where to read the limits, the defaults and the result. `run.start` starts a script of the workspace, or local inference ([Inference Runs](interpretation.md#inference-runs)). `run.list` shows the managed runs and the script that you attached yourself, `run.logs` reads the output of a run, and `run.stop` stops a run.

The path of the script is relative to the workspace, because the review card names the file that runs. Any other path fails with `run.script_refused`, and the message for a file of the workspace gives the path to use. When you give no id, the runner makes the id from the file name of the script and a number, such as `train-1`. A local inference run gets an ID such as `inference-1`.

## Start and State

A managed run can enter the `starting`, `running`, `paused`, `finished`, `exited`, and `failed` states. The runner sends a `run` event of change `runner` each time a run changes state. The agent waits for that event with `events.wait`, or it reads `run.list`.

A run enters `running` after its script writes its stream link and the runner connects. A run that ends with exit code 0, or after a stop, enters `exited`. A run that ends with another code or by a signal, or writes no link file within 120 seconds, enters `failed`. For a signal, `error` names the signal and says that the script did not end by itself. The system can send such a signal when the machine has no more memory.

When a run fails before the app attaches to it, the instrument page shows **Run Failed** with the reason. For a panel without data, `panel.data` gives the same title in `source_gate`. The detail says how the script ended and gives the location of the output log. Read the output with `run.logs`.

The script that you attached yourself, with `--url` or from the landing screen, shows with the id `user` and `managed` false.

## Finished Runs

A hosted script with an active model watch enters `finished` after its last step. The process keeps the final weights and answers `run.eval`. The run also keeps `kept/checkpoint-<step>.pt` after the last update. Open any project instrument or scrub its retained steps.

To train again from the start, use `run.start` with the same script and a new run ID. The finished process exits when you stop it or close the app. A viewer without the `finished_runs` capability sees the compatible `paused` state.

If a script removes its watch or calls `caliper.close()`, call `caliper.finish()` first, after successful training. This call returns immediately outside a managed run. The Examples feature check also requires this call. Install the Examples feature again after an app update if an older managed runtime lacks it.

## Fork

Caliper cannot fork a run. `run.fork` refuses every call, shows no approval card, and starts no run. No permission mode and no rule enables it. The permission to start a run with `run.start` does not include a fork.

The refusal has the code `run.fork_unavailable`. For an agent in the mode Read only, it has the code `command.denied`, because the mode refuses each change first.

## Stop

`run.stop` asks the script to end at its next checkpoint, and the script ends with the exit code 0. When the process is still alive after `kill_after_s` seconds, the runner asks it to end by its process id. After 2 more seconds, the runner ends it by force. A run without a connection yet ends at once. No process outlives the app, because the app stops each run with these steps when it closes.

## Review Cards

A managed run executes Python code on your computer. In Ask and Accept edits modes, `run.start` returns an [approval ID](run-control-and-events.md#approval-events) at once. The script starts only after you approve the card. No rule of a session and no saved rule removes this card. The mode Allow all runs it without a card. The mode Read only refuses it. `run.fork` shows no card, because Caliper [cannot fork a run](#fork). The card shows the script, the arguments, the parameters, and the Python interpreter path and source. Your approval holds for this request, for the Python and for the script file. Caliper checks the choice of the Python and the file metadata of the Python and the script at approval and immediately before launch. If either check detects a change or cannot verify a file, the run needs a new review. Caliper then passes the reviewed path to the operating system. `run.stop` is a `run` command as in [Run Control and Events](run-control-and-events.md#approval-rules): it asks the origins `agent` and `mcp`, and a rule can allow it.

## Logs and Files

The runner writes the standard output and the standard error of each run into `output.log` of its folder, `runs/<id>/` in the workspace. The same folder holds the checkpoint files. `run.logs` returns the last lines of the log, from at most the last 256 KiB of the file.

The link file holds the stream link with the right to control the run. It is in the folder `run-links/` of the [app-data folder](../reference/folders-and-environment.md) and not in the workspace, because other tools can read a workspace. Only you can enter this folder, and Caliper removes the file when the run ends. No other name gives this link. The link in `server.url` gives the [right to watch](../python/stream-links.md#rights-of-a-link). In a managed run, `caliper.serve()` and the MNIST example print no link. Do not print `server.url` in your own script, because `run.logs` returns each line of the output, and each reader of that link can watch the run.

The app sees each exit of a managed run, also a crash. After the process ends, the app does not connect to the link again, because another process can listen on the same port. The page keeps the last frames of the run.

## Two Runs in One Panel

The app attaches to one run at a time. It attaches to a new run when that run becomes ready. The commands `run.state`, `run.set_param`, `run.action` and `run.pause` can name the run that they act on. `run.state` only reads the run, thus the app keeps the run that it shows. The other three commands can name a run that the app does not show. In that case, the app switches its attachment to that run at the next frame.

A panel can draw data from a run that the app does not show. The catalog source `run:<id>/<view>` names a series, heatmap, or image view of the managed run `<id>`, such as `run:train-1/loss` or `run:train-1/sample`. The runner reads each view through its own connection and keeps data until the app closes. Each series keeps at most 262,144 values, and each heatmap or image view keeps its latest snapshot. A panel draws these sources as it draws `live:<view>`.

When a heatmap or image view sends step stamps with one shape, the runner keeps up to 64 snapshots per view and at most 64 MiB for all views of one run. The catalog lists the kept step numbers as `run:<id>/<view>/steps` and the stacked snapshots as `run:<id>/<view>/history`. One panel with `run:train-1/loss` and `run:train-2/loss` shows two managed runs on one step axis. `catalog.list` with the kind `run` lists all of these sources.

## Errors

[Managed and Live Runs](../reference/refusal-codes.md#managed-and-live-runs) lists the codes of the run commands. A command also fails with `command.not_available` when the session has no model runner. `run.start` fails with `history.conflict` when Caliper detects a change of the reviewed Python interpreter.
