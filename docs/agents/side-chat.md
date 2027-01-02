# Side Chat

The side chat is a pane in Caliper App where your own agent works with you over the Agent Client Protocol (ACP). It supports Claude Code and Codex through their adapters, Antigravity, opencode, and any other ACP agent that you add by command. [Agent Roles](agent-roles.md) explains when to use the side chat and when to use Caliper AI. When you ask the chat agent for a custom model view, [Instrument Design](instrument-design.md) explains the design method and lint rules.

## Side Chat Access

Click **Chat** in the page bar of a blueprint or live page to open or close the pane. When the control moves into the overflow, click **Actions** first. The button shows a bronze outline while the chat stays open. The chat occupies the right column of the window. It takes 28 % of the window width and at least 300 points, and the minimum grows with the text scale. The page bar, run bar, status bar, jobs tray, and approval cards keep their places, and the page fills the space beside the column.

The chat stays open when the page changes. For each un-staged `blueprint.new`, `blueprint.open`, and `instrument.open` from the chat agent, the app shows the blueprint page. When the agent stages a draft with `staged: true`, the app holds it offscreen until `blueprint.check` passes and reveals the verified instrument. Thus you see the verified blueprint beside the same conversation. A library instrument page is the exception, because an agent never closes it. There the blueprint opens in the session, the page stays, and the Event Log says how to switch to it ([Caliper CLI](../reference/cli.md)).

The app stores chat settings in `side-chat.json` in the app-data folder ([Folders and Environment](../reference/folders-and-environment.md)). The file holds the chosen agent, the custom agent name and command line, and whether the app offers the "always allow" options of an agent. It also holds the agent ids marked as local (`local_model_agents`) and whether the chat is open. It never stores a key.

## Agents

The app detects four agents by checks for their commands on `PATH`. It runs no program during detection.

<!-- BEGIN generated native_tables agent presets -->
| Agent | Launch Command |
|---|---|
| Claude Code | `npx -y @agentclientprotocol/claude-agent-acp` |
| Codex | `npx -y @agentclientprotocol/codex-acp` |
| Antigravity | `agy acp` |
| opencode | `opencode acp` |
<!-- END generated native_tables agent presets -->

The first program in each command must be on `PATH`. The adapters that use `npx` also need the agent on `PATH`. Claude Code needs `claude`, and Codex needs `codex`.

A custom agent has a name and one command line. The app splits the line into words as a POSIX shell does, with single quotes, double quotes, and backslashes only. It supports no variables, globbing, or redirection, and it executes the program without a shell. The chosen agent and the custom command belong to app settings, never to a workspace.

Caliper AI (`caliper-agent`), which powers ⌘K ([Caliper AI](inline-chat.md#side-chat-use)), can also run in the side chat. At each visible launch with no provider preset in settings, the app probes local Ollama on `http://localhost:11434` over loopback. Settings and ⌘K offer **Use Ollama** when local Ollama answers, with or without a selected model. To select a model, the probe prefers the first named model with tool support. If no model lists tool support, it selects the first named model without a capability list. It ignores models with a capability list that does not include tool support, and it selects no model when no entry matches.

The side chat applies stricter rules before it offers **Use Ollama** in the NO AGENT view and in the agent picker. It requires a selected model, usable Python, and, when set, a valid source tree. With no preset in settings, the local probe must select a model. When settings select the Ollama preset, the offer requires a valid endpoint and a model. **Use Ollama** selects Ollama in `side-chat.json`. On a local probe offer, it also saves the Ollama preset in provider settings and stores the probed model when settings hold no Ollama model.

You can also configure Caliper AI manually as a custom agent. It needs a Python interpreter with its dependencies and an Ollama model that supports tool calls. The command line is:

<!-- recipe -->
```text
/usr/bin/env PYTHONPATH=/path/to/caliper/python /path/to/python -P -m caliper.agent --preset ollama --base-url http://127.0.0.1:11434/v1 --model <model>
```

You can wrap this line in a small shell script and enter its absolute path as the custom command. On macOS, when Caliper App opens from Finder or the Dock (`SHLVL` and `TERM` unset), it reads the login-shell `PATH` and environment once at startup. This step uses `CALIPER_LOGIN_SHELL` with a two-second hang guard, thus coding agents and custom commands on that `PATH` start normally. Caliper AI connects to Caliper API through the connection file of its session. In Ask mode, edits wait on approval cards unless a session rule or a saved rule permits them. Accept edits and Allow all can apply ordinary edits directly.

The chat agent uses its own login. When it reports that it needs a login, the pane shows LOGIN with the login methods that the agent names. The app never asks for a key and runs no login flow. Sign in from your own terminal and choose Restart.

## Agent Startup

The chat agent starts when you send your first message. The app starts its command with the workspace folder as the working folder and sends three items:

- `initialize` with protocol version 1. The app declines file-system and terminal capabilities, thus the agent uses its own file and shell tools under its own permission settings.
- `session/new` with the workspace as `cwd` and one Model Context Protocol server entry named `caliper`. That entry launches Caliper MCP (`caliper-mcp`) from this build with the arguments `--origin agent --api-file <session connection file>`.
- Before the first message, a block for the assistant (`annotations.audience: ["assistant"]`). The block instructs the agent to edit blueprints through `caliper` tools and not to ask before it calls one, because the app asks the person. For question-only requests, it directs the agent to `docs/agents/instrument-design.md` to choose one primary geometric visual and continuous control without a widget list. It also directs the agent to stage drafts with `staged: true` and pass `blueprint_check` offscreen before first display.

`caliper-mcp` requires Caliper API. If the app started without `--api`, the side chat starts the HTTP interface on `127.0.0.1` at a free port and reports it in the conversation, the Event Log, and the status bar. It stops the HTTP interface when the chat agent exits or does not start, unless Open in browser issued a link from it ([Caliper API](http-api.md#app-startup)).

The connection file belongs to the session and is never `api.json`. Its token belongs to the chat agent and carries the origin `agent`. The app revokes the token and removes the file when the session ends. The origin comes from the token and not from `--origin`. The app validates and reviews the commands that the agent sends through the HTTP interface, and the journal records each command that changes the workspace. The agent never receives your session token.

If the app cannot write the connection file, the agent does not start. The conversation shows FAILED with the code `chat.no_api_file`, and the text under it names the API file of the agent and its path. Make the app-data folder writable, or free disk space. Then choose Restart, which sends the waiting message.

## Pane

Outside build mode, the pane fills the right column, and Selection sits to its left on the live page. In build mode on the blueprint page, it sits under Properties ([Builder Pane](../builder/builder-pane.md)). The header shows CHAT, the app mode for the chat agent (see [Modes](#modes)), the agent name, and Shared GPU when it applies (see [Local Models](#local-models)). It also shows the agent version, the agent mode, and a state tag. A FAULTS chip marks dropped agent messages and a closed pipe of the agent, and Restart appears when the agent must start again.

<!-- by hand: No declaration maps side chat tags to their state conditions and available actions. -->
| Tag | State | Action |
|---|---|---|
| STARTING | The agent starts and opens its session | |
| RUNNING | A turn runs | Cancel in the input row |
| STALLED | The agent sent no output before the silence limit expired | Cancel, Restart |
| STOPPING | A cancel waits for the agent to end the turn | Restart |
| LOGIN | The agent needs a login | Restart |
| EXITED | The agent process ended. The tag shows the exit status and the last line of standard error | Restart |
| FAILED | The agent failed to start, for example because it speaks another protocol version or because the app cannot write its [connection file](#agent-startup) | Restart |
| NO AGENT | No agent was found and no custom command is set | Use Ollama (when available), Custom command. Use Ollama requires usable Python, a valid source tree when set, and a selected model. The model comes from a local probe on a visible launch with no preset, or from the Ollama preset with a valid endpoint |

The app stops an agent that closes its input or its output and continues to run. The tag stays the same until the process ends. Then it shows EXITED with the exit status, and the FAULTS chip names the closed pipe.

The default silence limit applies to an active turn. Output from the agent resets the timer.

<!-- BEGIN generated registry limits acp_silence -->
| Limit | Value |
|---|---|
| Silence watchdog for ACP initialization, session setup, and active agent turns. | silence_watchdog (default_ms=30000, heartbeats=3, heartbeat_ms=10000) |
<!-- END generated registry limits acp_silence -->

Use this variable to change the limit.

<!-- BEGIN generated registry env CALIPER_ACP_SILENCE -->
| Variable | Effect |
|---|---|
| `CALIPER_ACP_SILENCE_MS` | Sets the silence limit in milliseconds or duration syntax for ACP setup requests and before the side chat marks a turn `STALLED`. |
<!-- END generated registry env CALIPER_ACP_SILENCE -->

The conversation holds your messages, the agent text, its thoughts as one line, and its plan. Each tool call appears as a row with its command name or title and its status (`pending`, `running`, `done`, `failed`, or `stopped`). The usual turn labels are DONE, STOPPED, DECLINED, LIMIT and FAILED. The app displays an unrecognized stop reason from a successful response if it has 1 to 64 bytes.

**Agent text** renders a small subset of Markdown: **bold**, `inline code`, fenced code blocks, bulleted and numbered lists, and paragraphs. Everything else appears as plain text with its marks removed: headings, emphasis, link and image text, HTML tags, quotes, and table rows. Nothing in the text is clickable or loads remote data. The app parses at most 64 KiB as Markdown. Outside code fences, it shows lines over 2,000 bytes as plain text. When a paragraph exceeds 8,000 bytes, the app shows that part as plain text. The next line can start a new paragraph. It cuts fenced code lines at 2,000 bytes. The conversation retains up to 256 KiB of text per item.

**Agent permission requests** appear as cards with the file, the change, and one button for each option that the agent offers. For a `*.blueprint.toml` file, the change appears as the compact diff of the approval cards, and Diff shows the full diff. For any other file, the change appears as a unified diff. The "always allow" option of an agent appears only when settings allow it.

**Command approvals.** A command that needs your approval, such as an edit of the open blueprint while review is on, waits on an approval card at the bottom of the window. The conversation shows one row for it, APPROVAL with the command and "waiting". After you decide, the row folds into the group of its call. If the content that a card showed changes while it waits, your approval no longer holds. Then a new card replaces the old one, and the row keeps waiting.

**Turn Undo.** When you send a prompt, the app opens an undo group for the token of that chat. The group ends when ACP reports that the turn ended. Undo appears below the prompt while its step is the newest step. Click Undo to reverse all edits in that step, including edits you approved on separate cards. The queue checks the step when it executes Undo. If another step comes first, the chat reports the conflict. If you edit the instrument during a turn, subsequent agent edits form a new step. An explicit command group takes precedence over the turn group.

An edit you approve after the turn ends gets its own step. An automatic turn can take more than one step when another edit would exceed the history byte limit. One Undo reverses an accepted preview. The history discards older steps when it needs space.

**Groups.** Consecutive calls of the same command fold into one row with the count, the approval outcome, and the status, such as "source.add ×9 · approved · done". A click opens the row. A group with a failed call, or with an approval that was denied, cancelled, or failed, uses bronze text and starts open. A single call without an approval stays a plain row.

**Input.** The input is one line that grows to six lines with Shift+Enter or Command+Enter. Click **Send** or press Enter to send a message. Shift+Tab changes the app mode. The agent picker beside it lists the agents by name, with NOT FOUND for those absent from `PATH`, plus Custom command and Local model.

## Modes

The app decides which agent commands wait for your approval card, regardless of what the agent itself asks. The mode appears as the framed word after CHAT in the header, and a click opens its menu. Shift+Tab steps through the first three modes while the input has keyboard focus.

<!-- by hand: AgentSettings::draw() in src/app/builder/agent_settings.cpp holds the local names and words arrays. -->
| Mode | Behavior |
|---|---|
| Ask | Edits of the open blueprint and commands that delete or overwrite saved data or run a Python loader wait for your card. Commands that change a run also need approval. This is the default. |
| Accept edits | Edits of the open blueprint apply at once. Every other command that required a card still asks. |
| Read only | The agent can read, propose changes through dry runs of blueprint edits and through preview edits, and withdraw its own approval request. The app refuses every other change and tells the agent why. |
| Allow all | Commands that the agent can use run without a card. A copy, a rename, a removal or an overwrite of a saved instrument and the replacement of a blueprint with unsaved changes still wait for your card. Run commands, managed runs, Python loaders, and the libraries of instruments run without a card. You choose it from the last menu item or in settings. The app saves it, and it stays on after a restart until you choose another mode. While it is on, a banner, ALLOW ALL with End, stays under the header, and the status bar shows `allow all for side chat`. End sets Ask. If the app cannot save the change, the banner stays with "Still saved" and settings explain why. |

No mode enables `run.fork`, because Caliper [cannot fork a run](managed-runs.md#fork). The permission to start a run with `run.start` does not include a fork.

A command that runs without a card because of a mode or rule appears as an APPLIED row that names what allowed it. A card offers approval or denial. For eligible commands, you can allow one use, allow the command for this session or save an allow rule. The app saves Always allow rules for this agent.

Settings (⌘,) configure the saved mode of the side chat and of Caliper MCP clients, Allow all included. They list saved rules under Permissions, each with Revoke. The modes and rules reside in `agent-permissions.json` in the app-data folder. On POSIX systems, the app creates the file with mode `0600`. You can also write this file by hand or from a script, as [Permissions File](#permissions-file) describes. No command, endpoint, Model Context Protocol tool, environment variable, command-line flag, or blueprint sets a mode or a rule.

An agent with its own file access can edit `agent-permissions.json`, thus the file gives no protection against such an agent. The app reloads the file when it changes, thus an edit by such an agent applies at its next command, not at the next launch. When the app reads a valid file, the side chat reports changes to modes and rules. [Change Notice](#change-notice) describes when you can revoke an added rule. A Python loader, a managed run or the library of an instrument is code with your rights, and it can also edit this file. Under Allow all, such code runs without a card. Modes do not affect Caliper AI in its widget role (⌘K), because its changes always wait in a preview until you choose Accept.

## Permissions File

`agent-permissions.json` in the app-data folder is a settings file that you can write by hand or from a script. The app writes the same file when you choose a mode, choose Always allow on a card, or choose Revoke in settings. The file is strict JSON in version 1, and the app keeps this format. On POSIX systems, the file owner must match the effective user ID of the app. Clear the group and other write bits. [App-Data Folder](../reference/folders-and-environment.md#app-data-folder) gives the folder for each OS.

### File Schema

<!-- by hand: The parser determines the JSON fields and validation rules without a complete schema. -->
| Field | Type | Required | Meaning |
|---|---|---|---|
| `version` | integer | Yes | Always `1`. |
| `modes` | object | No | The keys `chat` and `mcp`, with the values `ask`, `accept_edits`, `read_only` or `allow_all`. An absent key means `ask`. |
| `rules` | list | No | Objects with exactly the two fields `agent` and `command`. |
| `rules[].agent` | string | Yes | `mcp` for Caliper MCP and the other clients of Caliper API, or a side chat agent id: `claude`, `codex`, `antigravity`, `opencode`, `ollama` or `custom`. An agent id has 1 to 64 characters of `a-z`, `0-9`, `_` and `-`. |
| `rules[].command` | string | Yes | A command name from [Caliper MCP Commands](../reference/mcp-commands.md) that a rule can cover. `run.set_param`, `run.action`, `intervene.set` and `intervene.clear` take a target after a colon, such as `run.set_param:lr`. A rule for `instrument.copy`, `instrument.rename`, `instrument.remove`, `instrument.save`, `blueprint.new`, `blueprint.open` or `instrument.open` is an error. A rule for `loader.run`, `loader.create`, `loader.update`, `run.start`, `run.fork` or `app.launch` is an error of that rule only. It never applies, and the other rules apply, as [Rule Coverage](#rule-coverage) describes. |

A file over 1 MiB has an error. After the app retains 4096 distinct rules, another entry causes an error. [Input Safety Limits](../reference/limits.md#input-safety-limits) lists both limits.

### File Examples

This file lets Claude Code edit panels and lets Caliper MCP clients change one training parameter:

```json
--8<-- "examples/documentation/rules/permissions.json"
```

This file sets only the mode of the side chat. The `mcp` mode stays Ask, and no rule applies:

```json
--8<-- "examples/documentation/modes/permissions.json"
```

This script adds one rule, with the macOS path of the app-data folder. It takes the lock that the app takes for its own saves, thus the two writes never mix. It writes a temporary file, which `mkstemp` makes with mode 0600, and then renames that file:

```python
--8<-- "examples/python/add_rule.py:script"
```

The rename of a save, by the app or by this script, replaces a symbolic link at the path with a regular file. Thus keep the file itself in the app-data folder, and not a link to a file in another folder.

### Reload

The app reloads the file when it changes on disk, with no restart. Before each governed agent command, the app checks file existence, size and modification time. On POSIX systems, it also compares file identity, permission bits and owner. With a ready session, the app tries this check each frame unless the permissions lock is busy. After a refresh, the chat header shows the chat mode. The Allow all indicator can also reflect the mode for Caliper MCP. A reload applies a change in both directions: a new rule or a looser mode applies, and a removed rule or a stricter mode applies.

When a reload changes the modes, the rules or the errors, the app writes a line to standard error and an activity log entry. The line starts with `[session] agent-permissions.json reloaded`, then it names Allow all when Allow all is on and the number of errors when the file has errors. A mode that you chose in the app and that the app could not save stays in effect after a reload. The rules for this session also stay.

Each save of the app reads the file again under its lock before the app writes it, thus your edit stays in the file. An editor takes no lock. Thus an edit that an editor saves while the app writes the file can be lost. A script that takes the lock, as in the example, prevents this loss. When an editor saves the file in place, the app can read a partial file. The app then shows an error, and it reads the complete file at the next change.

### Change Notice

When a reload finds a change that this app did not save, the side chat shows a notice under its header. The change can come from another Caliper App, a script, an agent with file access or your own edit. The notice names each mode that changed, each rule that the file added and each rule that the file removed. A change that you make in this app, with a card, a menu or settings, shows no notice. An edit that the app reads at the start of its own save also shows in the notice.

Revoke removes the rule from the session and requests a save. The file changes only if the save succeeds. The notice shows an added rule that never applies as a rule error. A mode that changed to Allow all has End, which sets Ask, as the End of the Allow all banner does. Dismiss closes the notice and keeps the file as it is. A file with errors grants nothing. The notice retains the last changes but hides End and Revoke.

The notice stays until you act on each line or choose Dismiss. A change that the app read and that the writer then undoes before you act stays, and a second line shows the undo. End and Revoke show only on a line that the file still holds. The notice lasts while the workspace stays open. When the app opens a workspace, it reads the file as it is, and the notice starts empty.

When the lines do not fit in the pane, the last line gives the number of the other changes. When no line fits, the heading gives this number.

### Invalid File

A file with an error grants nothing. No rule from it applies, and Accept edits and Allow all read as Ask. The app cannot use the file at all in these cases, and it then applies the defaults, Ask and no rules:

- The app cannot read the file, or the file is larger than 1 MiB.
- On POSIX systems, the owner differs from the effective user ID or a group or other write bit is set.
- The file is not a JSON object, or its `version` is not the integer 1.

In the other cases of an error, Read only in the file still applies, because it only restricts. These cases are:

- The file has a field other than `version`, `modes` and `rules`.
- `modes` is not an object, or it has a key or a value that the table does not list.
- `rules` is not a list, or an entry follows 4096 distinct rules that the app retained.
- A rule is not an object with exactly the two string fields `agent` and `command`, or its agent is not an agent id.
- A rule names a command that no rule covers. A rule for one of the six commands that can start code is an error of that rule only, as [Rule Coverage](#rule-coverage) describes.
- A rule of `run.set_param`, `run.action`, `intervene.set` or `intervene.clear` has no target.

Settings show the number of errors and the first error under Permissions. An error names a key of the file only when the key is a valid agent id. When you fix an error, the reload shows the next error at once. After a read fails, the app reads the file again at the next check.

The app does not write over a file with errors, thus the file keeps your text. When you choose a mode or Always allow, the save fails with the message "The agent permissions could not be saved: the file has errors. Fix them, then choose again." A mode other than Allow all applies in the app at once. Allow all and an Always allow rule apply only after a successful save. The card then stays open and shows the message in its warning line, and you can choose Allow once or Allow always for this session. The side chat shows the message for a mode as a notice. When you fix the file, the reload removes the message. A mode that you chose meanwhile stays in effect, and settings say which mode the file holds until you choose the mode again.

The app does not wait for a second app that saves the file at the same moment. The save then fails with the message "Another process holds the permissions file.", and you can choose again.

### Rule Coverage

A rule in the file covers the same agents and commands as Always allow on a card. A rule lets one agent run one command without a card. The command must be open to agents, and it must change something, because a read never asks. The commands `instrument.copy`, `instrument.rename`, `instrument.remove`, `instrument.save`, `blueprint.new`, `blueprint.open` and `instrument.open` bind their card to the content that it shows. No rule covers these seven commands, and a rule for one of them is an error. Read only beats every rule. In every other mode, a card that shows data loss asks.

No rule lets a Python loader, a run start or the library of an instrument run without a card. The commands `loader.run`, `loader.create` and `loader.update` can run the script of a Python loader. `run.start` starts a managed run. `run.fork` refuses every call. `app.launch` can start the native code of an instrument library. No rule covers these six commands, and no card of theirs offers a rule. A rule for one of them in the file is an error of that rule only. The rule never applies, also for a loader that runs no Python or a launch that starts no library, but the other rules of the file apply.

The app keeps such a rule in the file when it saves. Settings show the number of such rules and the first under Permissions, and each rule has Revoke. Allow all can bypass approval for available commands, and Read only refuses them. No mode and no rule enables `run.fork`.

### User-Level File

The app reads one rules file, the file in the app-data folder. A workspace, a project or an instrument folder has no rules file. A file of this name in such a folder is an ordinary file. Thus a project that you download can never grant its own permissions. `CALIPER_DATA_DIR` moves the whole app-data folder, and you set it, not a project.

## Local Models

Your chat agent may run its model on your own machine, such as opencode with a model from Ollama. The app cannot detect where an external chat agent runs its model, thus you mark it yourself. Choose Local model in the agent picker to set or clear the mark for the chosen agent. The mark attaches to the agent id, thus it returns when you choose the same agent again. When you choose **Use Ollama** on a loopback address, the app sets the local mark automatically.

While a training run streams into the app (the app attaches to a live session) and the chosen agent carries the mark, the chat header shows **Shared GPU** after the agent name, framed in bronze. The label indicates a local model and a live attachment. You can mark a model as local regardless of its address. The app does not check which GPU each process uses. [GPU Sharing](inline-chat-setup.md#gpu-sharing) gives advice for that case.

## Ask in Chat Action

Ask in chat in the Caliper AI prompt on the blueprint page opens the side chat with a draft. The draft holds your request in the input and, above it, one chip for each context block. The blocks hold the blueprint fragment of the target, its sources, the widget conversation, the preview diff marked as not applied, and the target ids. The app sends nothing until you submit the draft, and Clear drops the context. The app sends the blocks as embedded resources if the chat agent accepts them and as text if not. A handoff in the app omits the panel render.

## Conversation Commands

The `chat` commands read the side chat conversation and act on it as the pane does. Only your own UI in the desktop application sends them, with the origin `ui`. The app refuses them for every other origin. Caliper MCP and Caliper AI do not offer them as tools. Thus an agent cannot write to its own conversation or answer its own permission request.

`chat.get` reads the header and the items that changed after a stamp. `chat.send` sends a message, `chat.cancel` stops the turn that runs, and `chat.answer` answers a permission request of the agent. [Session-Only Commands](../reference/mcp-commands.md#session-only-commands) lists the arguments.

Each change of an item takes the next value of one counter, the change stamp, and the item keeps the stamp of its last change. A reader keeps the `stamp` of its last result and sends it as `since` in the next call. The result then holds only the items that changed, in the order of their changes. The `serial` of an item gives its place in the conversation. When `more` is true, the next call starts after the stamp of the last item. The app budgets 8 MiB for the item list, excluding the response header. It includes the first changed item even if it exceeds that budget. With no changes, the list is empty.

The conversation keeps 4,000 items and drops the oldest items when it is full. A reader with a stamp from before the drop gets the full conversation again with `reset` true, and replaces the items that it holds. The `trim_stamp` of each result is the stamp of the last drop, or 0, and a window that sees it change forgets the view state of the items that went. The header of each result holds what the header of the pane shows.

`chat.send` follows the rule of one turn at a time. During a turn, or while a message waits for the agent to start, the app refuses it with `acp.turn_active`. Without an agent the app refuses it with `chat.no_agent`. A message makes the chat when it does not exist, but it does not open the pane. The text and the draft in the input of the pane stay as they are. If the agent cannot start, the conversation shows a FAILED row, and the result has the state `failed`.

`chat.answer` names the permission request by the `serial` of its item and the option by its `id`. A request that you answered or that the agent withdrew is closed. The app refuses an answer to a closed request with `acp.unknown_permission`, and the message names the outcome. These commands do not choose the agent, restart it, clear the draft, undo a turn or change a mode. Those actions stay in the pane.

The event `chat` of `events.wait` marks a change of the conversation ([Events](run-control-and-events.md#events)). It holds the state and the stamp, never the text, because every origin that reads events can read it. The app adds at most one `chat` event in a frame: when an item appears, when the status of an item changes, or when the header changes. A change of the header, such as the state, the stalled flag or a mode, also takes a stamp. A text that only grows adds no event, thus a long reply does not push other events out of the ring. A reader that shows the text while it grows calls `chat.get` with its stamp.
