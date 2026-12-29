# Agent Roles

Agents in Caliper App work in two roles. The **side chat** is a chat pane where your own agent, such as Claude Code, Codex, Antigravity, or opencode, handles conversations and larger tasks. **Caliper AI** works inline on one target at a time, such as a panel, selection, dropped file, or property. It shows its change in place for you to accept or reject.

```mermaid
flowchart LR
    request["Your request"] -->|one target| widget["Caliper AI"]
    request -->|bigger job| chat["Side chat"]
    widget -->|beyond one target| chat
    widget -->|preview, then Accept| commands["Command layer"]
    chat -->|commands| commands
```

Both roles act on Caliper App through the command layer, and Caliper AI hands larger requests to the side chat.

## Shared Traits

Both roles speak the Agent Client Protocol (ACP) to the app. Thus the app shows their messages, thoughts, and tool calls in the same way, and a Stop control cancels either role.

Both roles act on the app through its command layer. Every blueprint edit is a command. The app validates blueprint edits and records undoable edits in the workspace journal. Approval depends on the command, the permission mode and any applicable rule. In Allow all, a copy, a rename, a removal or an overwrite of a saved instrument still requires approval. In Ask mode, an ordinary edit to the open blueprint waits for review unless a session rule or a saved rule permits it. A command that starts code, such as a Python loader, a run or the library of an instrument, waits for a card that no rule removes. Only Allow all runs it without one. The inline prompt shows a preview for acceptance. Side chat and outside clients use their respective permission modes.

The app identifies each command sender from the request token, not from request headers. Commands with the token in `api.json` use the MCP permission mode. Chat and inline sessions receive separate tokens. The chat uses its permission mode and the inline prompt uses preview acceptance. Reads and permitted edits can run without a card. The app prints your session token when the HTTP interface starts, or reads it from your token file (`--api-token-file`). The app writes this token to no file ([Caliper API](http-api.md#command-origin)).

You review a pending change on its approval card. The card opens in a strip at the bottom of the window, above the jobs tray, on any page. The page of **Open in browser** shows the cards of its own requests above its status bar. A card shows the command, target, and origin badge: `Caliper MCP`, `Side chat`, `Caliper AI`, `Caliper API`, `UI piece`, `Builder`, `App`, `Caliper Web`, or `Viewer`. For example, a card can show "panel.patch · Loss and accuracy". For a blueprint edit, it shows each changed key with its old and new values, the validator warnings, and the full diff under Diff. For saved data, it shows what the command would overwrite or delete, such as "Instrument run42-dashboard overwritten".

The card has no time limit. On the blueprint page, the target panel carries a REVIEW mark.
Approve applies the change that the card shows. Deny rejects the request.
If the content changes, Caliper can ask for a new review.
The card also closes if the command or session ends.
Activity records the request and its answer.

The agent gets an approval ID at once.
The [approval events](run-control-and-events.md#approval-events) give each client the same request and decision.
The agent reads the output with `approval_result`.

Both roles share one journal and one undo history, and their commands run one at a time in one order. An agent produces data (blueprints and loaders), never code that runs in the app process. The [Trust Model](../instruments/trust-model.md) explains why that rule matters.

## Side Chat

The side chat handles conversations and multi-step tasks. For example, you can ask: "Load the CSV files in runs/, write a loader that joins them on step, and build loss and accuracy panels." The chat agent reads the files and writes the loader. After you approve the loader, the agent runs it, builds the panels, and reports what it did. When a task builds an interactive instrument for a live model, the agent follows [Instrument Design](instrument-design.md).

The chat agent is your own program, and the app starts it as a separate process. The app detects Claude Code (through its ACP adapter), Codex (through its adapter), Antigravity, and opencode. You can also add any other ACP agent by its command. The chat agent calls Caliper tools through Caliper MCP. It also uses its own tools, such as file edits, shell commands, and web search, within its settings.

## Caliper AI

Caliper AI in its widget role handles one small change or question about one target in a few seconds. For example, you select twelve points on a loss curve, press ⌘K (Ctrl+K on Windows and Linux), and type "Make a table of these points". A preview table of those rows appears in the layout beside the blueprint diff. Accept applies the change, Reject discards it, and Refine sends a follow-up request.

Caliper AI (`caliper-agent`) is Caliper's built-in ACP agent and runs in a separate process. In a widget session, the app supplies the target context: the blueprint fragment, data schema and sample, panel image, and selection. The session permits only the commands that apply to that target.

## Role Differences

<!-- by hand: The comparison states the purpose, the cost and the data path of each agent for a reader. -->
| Aspect | Side Chat | Caliper AI (Widget Role) |
|---|---|---|
| Purpose | Conversations and larger tasks: new instruments, loader scripts, project code, and explanations | One panel, selection, dropped file, or property in a few seconds |
| Agent | Your own ACP agent: Claude Code, Codex, Antigravity, opencode, or any custom command | `caliper-agent`, Caliper's built-in ACP agent |
| Model | Any hosted or local model that your agent supports | Claude Haiku 5.5 at low effort by default, another hosted model, or a local model server |
| Login | Done once in your terminal with the agent itself. The app never sees a credential | A provider key stored in the system credential store. A local model server needs no key |
| Cost | Your external agent plan or account | Your provider account, billed per token. A local model has no bill |
| Capabilities | Caliper tools plus the agent's own tools for files, commands, and the web | Only the commands that apply to the target, with every change shown as a preview first |
| Change Application | Direct application, with approval cards where rules apply | One undo step when you accept the preview |
| Data Destination | Your external agent's model provider, or nowhere for a local model | Your chosen provider, or nowhere for a local model |

## Cost and Login

With the side chat, you pay for your external agent as you already do. Caliper adds no fee, but a long session counts against your plan limits like any other session. You sign in once with the agent's own command in your terminal.

Caliper AI bills each hosted request to your provider account by token usage. Each widget request stays small because the app supplies the target context up front, and the agent finishes in one or two rounds.

For Claude, create a key in the Claude Console. The app stores the key in the macOS Keychain, shows only whether a key is set, and provides a control to remove it. The app passes the key only in the agent environment at startup. The key never appears in a file, log, journal, or command line. [Caliper AI Setup](inline-chat-setup.md) lists the steps.

## Local Operation

Both roles can use a local model on your own machine. Local operation costs nothing per request, but your computer performs the inference.

- **Side chat:** On macOS and Linux, side chat can start an ACP agent that supports the selected model. The app needs no extra setup. One example is opencode with a model from Ollama.
- **Caliper AI:** Offers presets for Ollama and LM Studio without a key in its settings. A model must support tool calls to drive the app, and **Probe** checks both tool calls and image input. [Caliper AI Conformance](inline-chat-conformance.md) lists model results on the test tasks.

A local model shares hardware with everything else on your computer. On a Mac, it shares the GPU and memory with a training run that streams into the app, and both slow down. While a live run is attached, settings show Shared GPU for a loopback preset. The ⌘K prompt shows the same notice if the app can start that preset. The side chat header shows the same tag after you mark the chat agent with **Local model** in the agent picker. Because the app cannot detect where an external agent's model runs, [GPU Sharing](inline-chat-setup.md#gpu-sharing) gives advice for that case.

## Privacy

Both roles send your prompts, and any data that the agent reads through the app, to a model provider. This data includes catalog entries, data samples, blueprint text, and panel images. When the model runs on your machine, none of this data leaves it. For example, Ollama's FAQ states that Ollama does not see your prompts or data during local operation.

The chat agent may also read files in the workspace folder or elsewhere with its own tools and send their contents to its provider. Its settings and mode, which the side chat shows, decide what it may do.

Caliper AI reads only what the app gives it and what its commands return. It talks only to its model provider and to the app on your machine. When you point it at a model server on another computer, the app warns you that your data leaves this machine.

## Role Permissions

The chat agent can write a loader script, fix a file, or look up information. Its own tools act outside the app, thus a file edit made with them bypasses the app journal and undo history. An agent in a mode that skips permission prompts edits files without review. You keep control through its permission prompts, which the app shows, and through its settings and modes.

Caliper AI in its widget role can use only the commands that apply to its target and preview their change first. It cannot delete or overwrite saved data, run a loader, change files, or run shell commands. A rejected change leaves nothing behind.

## Approval Modes and Permissions

Caliper App controls which agent commands wait on approval cards through four modes. In the side chat input, `Shift-Tab` cycles the first three modes, while the header menu and Settings select all four. Modes do not apply to Caliper AI in its widget role, because every widget change waits in a preview until you accept it.

<!-- by hand: AgentSettings::draw() in src/app/builder/agent_settings.cpp holds the local names and words arrays. -->
| File Value | Label | Behavior |
|---|---|---|
| `ask` | `Ask` | Default mode. Open-blueprint edits, saved-data changes, and code execution wait on a card. |
| `accept_edits` | `Accept edits` | Open-blueprint edits apply at once. Other governed commands still wait on a card. |
| `read_only` | `Read only` | Permits reads, dry runs, and preview edits. Refuses every other change. |
| `allow_all` | `Allow all` | Runs governed commands without a card. A copy, a rename, a removal or an overwrite of a saved instrument and the replacement of a blueprint with unsaved changes still wait for your card. |

The app stores modes and saved allow rules in `agent-permissions.json` inside the app-data folder. That JSON file holds `version` (`1`), `modes.chat`, `modes.mcp`, and `rules` entries that pair an `agent` identifier with a `command`. Caliper App checks this file once per frame and before each governed command, then reloads changes from disk without a restart.

Six commands that start code never match saved allow rules: `loader.run`, `loader.create`, `loader.update`, `run.start`, `run.fork`, and `app.launch`. A saved rule for any of those six commands never applies and reports a rule error, while valid rules in the file still apply.

When an external edit changes `agent-permissions.json` on disk, the side chat shows a `PERMISSIONS` banner under its header. The banner lists each mode or rule change and offers `Dismiss` to close the notice. It also provides `End` to return `Allow all` to `Ask` and `Revoke` to remove an added rule. [Side Chat](side-chat.md#permissions-file) documents the full schema, reload rules, and change notice.

## Chat Handoff

Use **Ask in chat** to send a draft to the side chat. These are examples.

- You choose **Ask in chat** in its prompt.
- The request goes beyond one target, such as a new instrument, a loader, project code, or a long explanation. The agent says so and offers **Ask in chat**.
- No agent can start, for example because no provider is set up or the chosen model lacks tool support. In that case, the prompt [names the cause](inline-prompt.md#inline-surface) and offers **Setup** and **Ask in chat**.

The side chat receives your request together with what Caliper AI knew. This context holds the blueprint fragment of the target, the schema and sample of its data, and your selection. It also holds the conversation so far, with the proposed change marked as not applied. The message appears as a draft in the side chat. Send it to continue with the chat agent.
