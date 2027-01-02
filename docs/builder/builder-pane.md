# Builder Pane

The builder pane is where you build a blueprint by hand on the blueprint page of Caliper App. You pick a source and a primitive, and you get a panel. Then you arrange the panels, edit their properties and see the blueprint text follow. Every change is a command of the builder session from the `builder` origin, so it is journaled. Each gesture is one undo step.

The pane is not on the live page, and Caliper Web shows a blueprint without it.

## Pane Access

There are three ways to the pane:

- **A new instrument.** In a project, click **New Instrument** or **+** at the end of the tabs. On macOS, **File > New Instrument** also has the F3 shortcut. The new blueprint opens in build mode. The new blueprint is called Untitled. Give it a name in Properties, or when you first save it. When `instrument.save` gets no id, it derives the workspace id from the title: its letters and digits in lower case, with one `-` for every other run of characters, or the id `dashboard` when untitled. For example, "Run 42" gives `run-42`.
- **Files dropped on the window.** A drop imports the files into the workspace. On the blueprint page, the pane opens in build mode with the new sources selected. On the landing screen, the open blueprint opens in build mode, or a new Untitled instrument opens when no blueprint is open. On the live page, a new Untitled instrument opens, and Sources lists the files beside the live sources. If the open blueprint has unsaved changes, the files go into it, so nothing unsaved is replaced. A library instrument's page says in Activity that a blueprint must be open.
- **An open blueprint.** Click **Build** in the page bar to turn build mode on or off. An instrument written as a blueprint found outside the workspace is drawn from its file and has no Build.

Click **Save** or press ⌘S to save the blueprint in `instruments/<id>/`. The instrument then has a tab in the project's workspace.

The first save of an instrument that was never saved opens the **Save Instrument** dialog. **Name** shows the title, and **ID** shows the id that the name gives, as `instrument.save` derives it. When the first proposal is in use, it gets `-2`, `-3`, and so on. The ID follows the name until you edit the ID. Press Return or choose **Save**. The dialog sets the title and saves the instrument under the id. If you press Return while the app still reads the list of instruments, the dialog saves when the list is ready. If you change the name or the ID before that, press Return again. Esc or **Cancel** saves nothing.

The Save of "Save changes to <name>?" opens the same dialog for an instrument that was never saved. Its Cancel also cancels the action that waited. **Open in browser** opens a saved instrument in a browser ([Browser Preview](#browser-preview)).

The open blueprint stays open, with its unsaved changes, when you go Home. If the blueprint has unsaved changes, the app asks "Save changes to <name>?" before New Instrument, before you open another instrument or another project, and before you close the window or quit with ⌘Q. The name is the blueprint's title. Click **Save** or press Enter to save and continue. **Don't Save** continues without a save. Click **Cancel** or press Esc to keep the current instrument.

If the workspace must open before the app can check the blueprint, the prompt immediately shows "Waiting for the workspace to open". Click **Cancel** or press Esc to cancel the action. When the workspace opens, the app asks about any unsaved changes.

A drop, the launches of Caliper API and `app.launch`, and the open blueprint's own instrument do not ask. An agent that replaces the open blueprint is reviewed on an approval card instead. After any replacement, ⌘Z brings the previous blueprint back with its unsaved changes.

## Session Recovery

At startup the app can reopen a recent project or demo, show the landing screen or attach to a run with `--url`. When the builder opens a workspace, it restores the open blueprint, its unsaved edits, and both history stacks. Undo and Redo use the same groups as before.

Each stacked preview keeps its edits and scope. The preview can open before its run attaches. Its panels read live data when their providers attach. If the saved edits no longer apply, Activity identifies the discarded preview.

An edit takes effect immediately. A background writer saves the current state. A normal quit, workspace close, or `SIGTERM` lets the writer finish. After a sudden stop, the builder restores the last complete checkpoint. If a write fails, Activity reports the error. The edit stays in memory for the next write.

If another program changed the saved blueprint, the builder keeps the working copy and marks it unsaved. The next save uses the usual overwrite review. A restart ends open agent turns and clears live run values.

## Layout Regions

Build mode keeps the page bar, the status bar, the jobs tray and the approval cards where they are. It divides the rest of the window:

<!-- by hand: The primitive list is local to pane_primitives() in src/app/builder/builder_pane_edits.cpp. -->
| Region | Place | Default Size |
|---|---|---|
| Sources | Left column, above Primitives | — |
| Primitives | Left column, lower part | 7 rows without scene |
| Canvas | Center, in the space that remains. The canvas is the largest region. | — |
| Blueprint text | Under the canvas, when Text is open | 30 % of the center height, at least 9 lines |
| Properties | Above the side chat, or the whole right column when Chat is closed | 45 % of the right column with Chat open |
| Side chat | Right column, lower part, when Chat is open | 55 % of the right column |

The left column is 17 % of the width (18 % with the chat open). The right column is 21 % (28 % with the chat open). On a small window, the text strip goes first, then the right column, then the left. The canvas keeps its minimum.

The page bar shows **Home**, **Build** and **Lock Layout**. A new instrument has no tab before its first save, and then the page bar also shows its title. In build mode, it also shows **Text**, **Undo**, **Redo** and **Save**. **Open in browser**, **Chat** and **Command** appear at the right. At narrow widths, click **More** for the other builder controls. Click **Actions** for the controls at the right. Tooltips show the available shortcuts. The status bar shows the code of the last refused or failed change, with its reason in a tooltip.

## Sources

Sources lists the open blueprint's own sources under Blueprint. Then it lists the workspace's catalog, grouped as Tables, Tensors, Live, Feeds, Pieces, and Metrics. Each row has the source's name and, in mono, its shape, such as `4,000 × 3` for a table or `f32 4×8×48×48` for a tensor. A blueprint source's shape is the one after its transforms. The triangle at the left of a table shows its columns and their types. The filter line narrows the list by name, id or column.

The Builder pane shortens long source names to fit the row. It keeps whole UTF-8 characters before the ellipsis (…). If the ellipsis does not fit, the name stays hidden.

Metrics are grouped by run, newest first. Each run is one line with its name, its number of metrics and its id. A click opens the run to its metrics, each named by its tag. Sources lists the newest five runs, and Show all lists every run. The filter searches every run by name, experiment or metric tag, and opens the runs it finds.

A click selects a row or a column and shows it in Properties. When you drag a row or column onto the canvas, the builder selects a default primitive. The binding must pass validation before the builder can add the panel.

- **Series** for a selected column, a rank-1 tensor, or a table with a numeric column after the first. A selected column in a known table must be numeric.
- **Heatmap** for rank-2 tensors outside the points rule.
- **Points** for `[n, 2]` and `[n, 3]` when `n` is at least 16.
- **Image:** `[H, W, 3]` and `[H, W, 4]`.
- **Table:** other tables.
- **Text** for a remaining tensor with one element. **Histogram** for other known shapes. For an unknown shape without a selected column, the builder tries **Table**.

A drop on a panel binds the source to one of that panel's slots instead. ⏎ Add in the header, Enter in the list or a double click makes the same panel without a drag.

Files that an import refused are listed under Refused, with the file's name and the loader's code, such as `pickle_refused` or `no_reader`. The reason is in the row's tooltip. The list stays until the next drop.

### Model Weights in `safetensors` Files

Use the `safetensors` package in the Python environment of your script. For a PyTorch model with contiguous tensors and separate storage for each tensor, save its state dictionary.

<!-- fragment: Supply the PyTorch model and a path in the workspace. -->
```python
from safetensors.torch import save_file

save_file(model.state_dict(), "weights.safetensors")
```

Drop `weights.safetensors` on the blueprint page in Caliper App. The loader adds one source for each supported tensor to **Sources** under **Tensors**. Drag a source onto the canvas to see its values.

The loader keeps the original tensor name in the file reference. The catalog uses a separate name for the source. For example, the tensor `0.weight` in `weights.safetensors` has the source name `weights_0_weight`.

The loader preserves the shape, type and bytes of the first group below. It converts `BF16` values to `F32` and records a warning on the source. For each unsupported type, it skips that tensor and gives a warning with its name and type. It still loads the other supported tensors in the file.

<!-- by hand: The reader in src/core/loaders/safetensors.cpp selects the conversion and skip behavior for each safetensors type. -->
| Loader Result | File Types |
|---|---|
| Original bytes | `BOOL`, `U8`, `I8`, `U16`, `I16`, `U32`, `I32`, `U64`, `I64`, `F16`, `F32`, `F64` |
| Conversion to `F32` | `BF16` |
| Skipped tensor | `F4`, `F6_E2M3`, `F6_E3M2`, `F8_E4M3`, `F8_E5M2`, `F8_E8M0`, `F8_E4M3FNUZ`, `F8_E5M2FNUZ`, `C64` |

The file contains the parameters and persistent buffers of the model. To resume a run with its optimizer state, step and controls, use a [Caliper checkpoint](../python/run-control.md#checkpoint-semantics).

### Piece Actions

Open the menu at the right end of a piece row. **Show Source** displays the manifest and source files in read-only tabs.
**Fork** copies the selected version under a new name in the workspace. The fork starts at version 1.

For a workspace piece, select **New Version** and open the tab for the file you want to change.
Select **Copy Source**, edit the text in your editor, and copy the complete file back to the clipboard.
Select **Use Clipboard** to preview the replacement. Select **Create Version** to save it alongside the previous version.
Each program in the open blueprint that used the selected version now uses the new one.
One Undo restores all its previous pins. Save the instrument to keep its new pins on disk.

When a demo workspace has no list of bundled files, Caliper replaces the files at all bundled paths and writes the list.
If a later update includes a piece version you created, Caliper keeps your version and its files.
The Event Log lists the path that the update skipped.

**Remove** deletes one workspace version. If a saved instrument pins that version, the refusal names the instrument.
The `instruments` field in `piece.list` lists the saved instrument IDs for each workspace version.
The `pinned_by` field lists programs in the open blueprint.
If Caliper cannot read a saved instrument, the palette shows a warning and lists the pieces it can read.
Caliper refuses removal until it can check all instruments. It also protects versions that Undo or Redo can restore.

## Primitives

The eight blueprint primitives are Series, Heatmap, Points, Histogram, Table, Image, Text, and Scene. A click adds a panel of that primitive, bound to the selected source. A series takes a table's first column as x and its other numeric columns as lines. A primitive that the selection does not fit is faint, with the reason in its tooltip, and a click on it changes nothing. For a tensor with too many dimensions, such as a four-dimensional tensor for a heatmap, the reason says to slice or reduce it under Transforms in Properties. Every primitive needs a fitting selection, except Text, which starts with the text "Text", and Scene, which binds a live scene or hosts GPU pieces from the Pieces group ([Pieces](../agents/pieces.md#builder-pane)). A drag of a primitive onto the canvas places the new panel where you drop it.

## Canvas

The canvas draws the blueprint as the page does outside build mode. While the blueprint has no panel, the canvas shows "No panels" and "Drop a data file, or pick a source in Sources".

<!-- by hand: BuilderPane and BuilderCanvasInput handle selection and drag gestures. The layout and drop rules in builder_pane_layout.cpp and builder_drop.cpp determine the result. -->
| Gesture | What it does |
|---|---|
| A click in a panel | Focuses it with a bronze frame and shows its properties in Properties. ⌘K then opens the inline prompt in that panel. |
| Dragging a panel's title strip | Moves the panel. A drop on another panel's edge puts it beside, above or below that panel. A drop on its center puts the two in tabs. A drop on the band along the canvas's border puts it at that edge of the whole layout. |
| Dragging the rule between two panels | Changes their split's share, in hundredths, shown beside the pointer. A split of more than two panels shares its space equally and does not move. |
| ⌫ | Removes the focused panel. |

You can remove a panel in build mode and on the blueprint page in three ways: the × at the right end of the panel's title strip (at the top right corner for a panel in tabs), Remove panel in the right-click menu, or ⌫ or Delete on the focused panel. The keys do not work while a text field, the command input or the inline prompt has the keyboard. Each way is one undo step, and ⌘Z brings the panel back where it was. No way is offered while the inline prompt is open or a ⌘K preview is shown. Accept or Reject the preview first. An instrument drawn from a file outside the workspace offers none of them.

A panel with `closable = false` hides its × button, hides Remove panel and ignores ⌫ and Delete. Click Lock Layout in the page bar, or toggle Lock layout in Properties, to lock the whole instrument. While the layout stays locked, every panel hides its close controls and title strips do not drag. Dividers do not move, and layout commands fail with `layout.locked`. Click Lock Layout again to unlock the instrument.

During a drag, the rectangle where the item would land has a bronze outline. A drop that does not fit has a gray outline with the reason in a tooltip, and nothing changes on release. A source held over a panel shows the panel's slots as rows, and the slots it fits are in parchment.

## Properties

With a panel focused, Properties shows:

- **Panel:** its id, its primitive, its title and its Closable flag. A new id renames the panel everywhere in the blueprint. A new primitive keeps the bindings and options that it takes.
- **Bindings:** one row for each slot of the primitive, with required slots marked by an asterisk. A series has one row per line and one more to add a line. A click opens the choice of the blueprint's sources and their columns. The ones that do not fit are faint, with the reason in their tooltip. × removes a binding, except from a required slot.
- **Options:** exactly the options of the primitive. These are labels, ranges, the log flags, the colormap as four swatches, bins, a table's columns as one flag each, and a text panel's text. A range is empty until set, and the data's extent shows dimmed as a placeholder.

With a source selected, Properties shows its id, its catalog id and its shape. For a tensor it also shows its transforms, each with its fields and the shape after it. Slice, Reduce and Normalize add a transform, and × removes one. A catalog source that the blueprint does not read yet is added by its first transform or by the first panel made from it. For a source in the open blueprint, click **Command** beside what it reads or beside its transforms. The Caliper AI prompt opens for that property ([Caliper AI](../agents/inline-chat.md)).

A slice's or a reduce's axis is a choice of every axis of the step's input, each with its index range, such as `axis 1 · 0–3` for an axis of 4. Where the source carries names, the axis also has its name, as in `axis 0 layer · 0–3`. A tensor from a safetensors file has no names. While the shape is not known, as for a live view before its first snapshot, the axis is a number. A slice takes one axis. A reduce takes a list of axes, and a click on an axis adds it or takes it out. The last axis stays, because a reduce over no axis is not a reduce.

A slice accepts an index or a range. A reduction can use each axis only once.
The maximum number of axes equals the maximum tensor rank.
The blueprint and the loader use the same messages for these errors. Each identifies the field in its own input.

When you add, change or remove a transform, Properties keeps all fields of the other transforms. These fields include state references and `x` extensions.

An index outside a slice's axis range is set to the nearer end, such as `3` for a `7` typed on an axis of 4. The field then says `7 is outside 0–3` until the next change of the transforms. A negative index counts from the end, as the blueprint format says.

With nothing focused, Properties shows the blueprint's title, description, Lock layout flag, numbers of panels and sources, and file (plus its workspace id when saved). Text and numbers apply as you type.

## Blueprint Text

Click **Text** to show the blueprint TOML beneath the canvas. Click **Edit** to edit it. Click **Done** or press Esc to leave the editor.

The editor submits valid text to the session. If the editor still waits for a reply to an earlier edit, the new draft stays in the editor. The reply updates the open blueprint and leaves the new draft intact.

For invalid text, the editor marks each line that has an error. The mark shows the error code and the tooltip gives the message. The editor updates both in the frame of the edit. When the line has no more errors, the mark and tooltip disappear.

The panels keep the last valid blueprint. Other changes wait until you correct the text or leave the editor. The text strip shows changes from the canvas or Properties and scrolls to the changed line.

## Browser Preview

Click **Open in browser** to open the preview in your default browser. Caliper Web opens the instrument of the app window. The page draws an open instrument with its unsaved changes, and the status bar of the app window then says so. The controls of the page act on the same session as the ones of the app window. The app continues to run the instrument while other windows cover its window. The button works in build mode and outside it. [Caliper API](../agents/http-api.md#get-v0blueprint)

The page has the tab row of the app window, with the same marks on the tabs. A tab names the instrument, thus the page has no page bar above the row. A viewer link has no tab row, and its page bar shows the title of the instrument. The page and the app window show the same instrument. A tab that you press in the page opens its instrument in the app window, and the page follows each change of the app window. Thus the address of the page names no instrument. If the open instrument has unsaved changes, both windows show the question about them, and you can answer it in each window. A new instrument, or a copy that Save makes, also needs a name. You enter that name in the app window, and the page says "Enter the name in the app window." until the dialog closes. When the app window is on Home, a tab of the page takes it to the instrument. The texts and the controls of the page have the default [Interface Size](../agents/inline-chat-setup.md#settings-access) of the app.

The page shows the run bar of the app window above the panels. The bar gives the state of the run and its newest step. For the MNIST demo it also gives the batch accuracy and the loss. While a new run starts, the bar shows Starting Run. Each panel title shows the step of its data as in the app window ([Host Loading Gate](../development/piece-interfaces.md#host-loading-gate)). A late source also has the age of its data.

The status bar of the page has the items of the app window, in the same order. It shows the renderer of the browser in place of the renderer of the app. Directly after the connection of the app with the script, it shows the state of the connection of the page with the app. It does not show the address of Caliper API. A viewer link shows the renderer, the run, its connection with the app, the numbers of panels and sources, and `layout locked`. The layout belongs to the instrument, thus you lock it and remove panels in the app window alone.

When you change the instrument or start a new run, the page shows a cover until the instrument is ready. During a temporary connection loss, the page dims the last view and disables input. Input returns after the browser draws a valid snapshot. The button is disabled, with the reason in its tooltip, for a blueprint that was never saved and for an instrument written as a blueprint found outside the workspace.

The link carries a single-use launch code, which the page exchanges for a browser session that reads the instruments of the project. A new link ends the browser session of the last one. If you started the app without `--api`, the button starts Caliper API as the side chat does. It uses a free port of 127.0.0.1 only, with new tokens, and the status bar shows `api 127.0.0.1:<port>`. The HTTP interface stays on until the app quits, because the browser page continues to read the instrument's data. [Caliper API](../agents/http-api.md#app-startup) describes what the link carries and who can use it.

## Keys

<!-- by hand: BuilderPane::keys in builder_pane.cpp, blueprint_page.cpp and blueprint_shortcuts.cpp handle these keys according to the current focus. -->
| Key | Action |
|---|---|
| ⌘Z, ⇧⌘Z | Undo and redo, unless a text field has the keyboard; on the blueprint page too |
| ⌘S | Save |
| ⏎ | Add the selection, in Sources |
| ⌫, Delete | Remove the focused panel; on the blueprint page too |
| ⌘K | Open the inline prompt or the page command input ([Caliper AI](../agents/inline-chat.md)) |
| ⌘F | Focus the page command input to find a panel |
| Esc | Cancel a drag or close the active editor or prompt. Clear the focused source or panel. |

Off macOS, each ⌘ is Ctrl.

## Undo and Journal

The pane changes the workspace only through commands of the builder session, from the `builder` origin. The import of files you drop is from the `ui` origin. A panel removed on the blueprint page is from the `ui` origin too. The commands of one gesture share a group, so a gesture is one undo step and one group of journal lines.

Undo and Redo use the workspace's one history, so they take back whatever came last. This can be a change made by hand, an agent's change approved on the approval cards, or an accepted ⌘K proposal. The pane refuses a change that the blueprint would refuse before it sends anything, and it gives the validator's reason.

Renaming a panel or a source, and editing the blueprint's title or description, send `blueprint.set_text` of the whole blueprint. A panel placed on another's left or at an edge of the whole layout is placed with `layout.set`.
