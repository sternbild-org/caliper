---
kind: reference
---

# Caliper AI Session Protocol

This page defines how Caliper App opens a widget session with Caliper AI, what a prompt holds, and what each answer carries.

## Widget Session Startup

Caliper App submits each read for the context bundle to the command queue.
It collects the results in later frames and waits for each `catalog.sample` job to end.
The inline prompt and Ask in Chat use the same reads.

Before opening the session, the app begins a stacked preview of the open blueprint with `preview.begin`. The call comes from the `ui` origin, as [Caliper API](http-api.md) describes for `X-Caliper-Preview`. Its scope names the panel, names the source for source properties, or stays empty for dropped files. The app then sends `session/new` with the preview id in `_meta.caliper.widget`:

```json
{"cwd": "/path/to/workspace", "mcpServers": [],
 "_meta": {"caliper": {"widget": {
   "target": {"kind": "panel", "panel": "curves"},
   "preview": "widget-curves",
   "scope": ["blueprint.get", "panel.patch"]}}}}
```

The `kind` field of `target` determines which other fields the app sends.

<!-- BEGIN checked native_tables target kinds -->
| Target Kind | Other Fields |
|---|---|
| `panel` | `panel` gives the panel id. |
| `selection` | `panel` identifies the panel that contains the selection. |
| `dropped_file` | `loader` gives the loader id, and `catalog` lists the catalog ids. |
| `property` | `panel` or `source` identifies the owner. The `path` field names the property, for example `"options.colormap"`. |
<!-- END checked native_tables target kinds -->

- `preview` is required and must match the id of a preview that the app began.
- `scope` is optional. Without it, the agent uses the full scope for the target kind.

The agent checks the field against strict bounds: at most 64 KiB and 16 levels, panel and source ids in blueprint form (a lowercase letter followed by at most 63 lowercase letters, digits, `_`, or `-`), a property path of at most 8 dotted names, at most 16 catalog ids, and at most 64 scope names. If a field is invalid, or a scope exceeds the rule, the agent refuses the session with error -32602 and `data.code` `agent.bad_widget`. A `session/new` without this field opens a session in the general role.

The answer session id starts with `widget-`. Its `_meta.caliper.widget` repeats the target, scope, and preview. On the Anthropic endpoint, its config options are `model` and `effort`, with defaults `claude-haiku-5-5` and `low` when you omit `--model` and `--effort`. On OpenAI-compatible endpoints, only `model` appears. No review option exists, because every change stays in a preview until you accept or reject it.

## Context Bundle

Before your request, the app sends what the model needs about the target. The window thread collects the bundle over frames through `read_context_bundle()`, while headless callers use `build_context_bundle()`. It returns the prompt content blocks, the tool scope from [Tool Scope](inline-chat.md#tool-scope), and the `_meta` object for `session/new`.

<!-- BEGIN checked native_tables bundle bounds -->
| Part | Content | Bound |
|---|---|---|
| Fragment | The blueprint fragment gives the target panel and its sources through their `from` chains as canonical TOML. It marks the panel in the layout and lists the ids, primitives and titles of other panels. | 16 KiB, at most 64 other panels |
| Source | Each catalog source at the root of a chain supplies its catalog entry and a sample. | 8 KiB each, at most 4 sources, 20 table rows or 1,024 tensor values per sample |
| Selection | The panel, points or range, selected rows with columns, and range bounds | 32 KiB, 1,000 rows |
| Render | The panel as a PNG when the model supports vision and the app can draw it | 1 MiB, 640 by 400 |
<!-- END checked native_tables bundle bounds -->

The loader and property blocks each use the byte limit for one source. For a dropped file, the import loader replaces the blueprint fragment. Separate source blocks can include entries, samples or errors. For a property, the app adds the path, current value and applicable part of the edit command schema beside the fragment.

The first block is text. It names the target, marks subsequent blocks as workspace data rather than instructions, and lists omitted parts. Each part uses a `resource` block, or a `text` block for an agent without embedded context support. Its text sits between `<caliper-data part="...">` (with `about="..."` when a part has a subject) and `</caliper-data>`. The app escapes markers inside the data, thus a cell or title cannot end its block. The render uses an `image` block, and every block carries `annotations.audience: ["assistant"]`.

The context bundle uses these limits by default.

<!-- BEGIN generated registry limits context_bundle -->
| Limit | Value |
|---|---|
| Maximum text bytes included in one Caliper AI widget context bundle. | 65536 |
| Maximum panel render image bytes included in one widget context bundle. | 1048576 |
| Maximum serialized bytes of selected rows included in one widget context bundle. | 32768 |
| Maximum selected rows included in one widget context bundle. | 1000 |
<!-- END generated registry limits context_bundle -->

With a known context length, the app targets a quarter of it for text and image. It estimates four characters per token and flags the bundle if it still exceeds the budget. If the text and image exceed the budget, the app first drops sample rows, then the list of other panels. Next it drops the render, sources of the blueprint fragment, catalog entries and selection rows, in that order. The target reference stays, but the app can shorten the blueprint fragment or loader.

## Prompts

`session/prompt` accepts four content block kinds. The agent declares `promptCapabilities.image` and `promptCapabilities.embeddedContext`:

<!-- by hand: No declaration maps ACP prompt block kinds to supported image formats and model input. -->
| Block | Model Input |
|---|---|
| `text` | The text |
| `resource` with `text` | The text |
| `resource` without `text` | The placeholder `[An embedded resource that is not text (<uri>) was left out.]` |
| `resource_link` | A line that names the resource |
| `image` (PNG, JPEG, GIF, or WebP) | The image when the model supports vision, or a line that notes its omission |

The agent applies this size limit to each prompt image.

<!-- BEGIN generated registry settings agent_api_image -->
| Setting | Value |
|---|---|
| Max bytes | 3.75 MB |
<!-- END generated registry settings agent_api_image -->

The agent withholds any block whose `annotations.audience` names only the user. A prompt holds at most 4 images and 200,000 characters of text. A follow-up prompt in the same session continues the conversation on the same preview.

## Answers

The answer to `session/prompt` carries the stop reason. Under `_meta.caliper`, it carries token counts in `usage` and, for a widget session, `widget`:

<!-- fragment: The ellipsis omits the usage fields from the session/prompt response. -->
```text
{"stopReason": "end_turn",
 "_meta": {"caliper": {"usage": {...},
                       "widget": {"preview": "widget-curves", "edits": 1, "handoff": null, "limit": false}}}}
```

<!-- by hand: The agent uses the result of each turn to set the edit count and limit flag. -->
| Field | Meaning |
|---|---|
| `preview` | The session preview id |
| `edits` | Number of edits in this prompt that changed the preview |
| `handoff` | `null`, or `{"kind", "reason"}` when the request belongs in the side chat |
| `limit` | The turn reached the request or tool limit, or the context was full. A provider output limit alone does not set this flag. |

**Handoff.** When a request does not fit the target or tools, the model calls the session tool `handoff` with a `kind` (`build_from_scratch`, `loader`, `project_code`, `explanation`, `another_target`, or `outside_scope`) and one sentence. The prompt ends at once with `end_turn`, and the `handoff` field populates. A thought with `_meta.caliper.status` `handoff` carries the same kind and sentence.

**Limits.** See [Agent Startup](inline-chat-startup.md#agent-startup) for the request, tool call and output token defaults. The option `--widget-requests <n>` changes the request limit from 1 to 20. A request or tool limit gives `max_turn_requests`. That limit also sends a thought with `_meta.caliper.status` `limit`, `edits` (applied edit commands), and `next` (the first unexecuted command, or `null`).

When a request does not fit the context, the prompt gives `max_tokens` and sends a thought with `_meta.caliper.status` `context_full`. A reply that stops at the output limit or the end of the context also gives `max_tokens` and sends no `context_full` thought.

After a request or tool limit, the reply lists edits from this turn and explains Accept and Refine. If this turn made no edits, the reply suggests Refine or the side chat. For example: "The change is not finished: the agent stopped at its limit of 6 model requests after 2 edits (source.add, panel.create). Accept applies the edits shown, or Refine lets it finish."

The card shows LIMIT and can shorten the reply. The app retains at most 4,000 bytes of reply text. For a long answer without preview edits, Text shows the stored reply.

## Session Closing

`session/cancel` stops an active prompt, which answers `cancelled` while leaving the preview intact. `session/close`, declared as `sessionCapabilities.close`, cancels an active prompt and waits up to 10 seconds for it to end. It then drops the session and answers `{}`. A sidecar holds at most 16 sessions.
