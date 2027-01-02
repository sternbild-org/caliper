# Manifest

Every instrument ships a manifest, a TOML file named `<stem>.caliper.toml`. Caliper App parses it before it loads any code. The manifest declares the instrument identity, the Instrument ABI epoch of a library build, an optional minimum host version, and required framework services. Caliper App also validates recognized optional fields such as `compat.torch` and `build.ui_stack`.

The key `[instrument].kind` declares how the instrument is built. The default, `"library"`, is an instrument written in C++ as a shared library that the app opens and calls. The value `"blueprint"` is an instrument written as a blueprint file with no library, which the app draws as a page and never executes. [Blueprint-Based Instruments](#blueprint-based-instruments) describes the manifest for `kind = "blueprint"`, and the rest of this page describes the manifest for `kind = "library"`.

## Search Order

For an instrument with a library, the manifest is a sidecar file in the same folder as the library, and the two share a stem. For an instrument with the stem `mnist`, the folder holds:

<!-- output: Platform-specific output files of the MNIST build. -->
```text
mnist.caliper.toml
libmnist.dylib           (macOS; the library prefix is `lib`)
mnist.dll                (Windows)
libmnist.so              (Linux)
```

The layout is flat. One folder holds any number of library instruments, and there are no subfolders or bundles. The loader parses each file that ends in `.caliper.toml` and looks beside it for the library, with or without the `lib` prefix. Caliper App shows a library manifest without its library as a failed instrument.

The app scans these folders at startup, in this order:

1. The development folders: the `caliper dev` folder and those given with `--instruments <dir>`, then those in `CALIPER_INSTRUMENT_PATH`.
2. The `instruments/` folder of the open workspace, when a workspace is open.
3. The user instruments folder, `instruments/` under the app-data root, or `CALIPER_USER_INSTRUMENTS_DIR`.
4. The app bundle plug-ins folder if available, otherwise `instruments/` next to the `caliper` executable.
5. Installed external demo instrument folders, in builder builds.

The app also finds blueprint-based instruments one folder down, as [Blueprint Search Order](#blueprint-search-order) says.

To install a library or blueprint instrument into the user instruments folder, run `caliper install <folder>`. For a library instrument, you can also put its manifest and library in that folder directly. When several folders hold copies of one instrument id, the app loads one of them, as [Several Copies of One Instrument](../development/compatibility-and-epochs.md#several-copies-of-one-instrument) describes. [Caliper CLI](../reference/cli.md#search-order) gives the search order in full, and [Folders and Environment](../reference/folders-and-environment.md) gives the folders on each platform.

## Schema

A library manifest requires `id`, `name` and `version` in `[instrument]` and `abi_epoch` in `[compat]`. All other keys are optional.

<!-- BEGIN checked manifests library -->
| Section | Key | Type | Meaning |
|---|---|---|---|
| `[instrument]` | `id` | string | Lowercase reverse-DNS identity, for example `ai.caliperapp.mnist`. See [Instrument IDs](#instrument-ids). |
| `[instrument]` | `name` | string | Display name. It cannot be empty. |
| `[instrument]` | `version` | string | Instrument version in strict semver format `x.y.z`. |
| `[instrument]` | `summary` | string | One-line description that the Inspector shows on the landing screen. |
| `[instrument]` | `tag` | string | Free-form category label, for example `EDA`. The Instruments table shows this label and sorts by it by default. |
| `[compat]` | `abi_epoch` | integer | Instrument ABI epoch of the build. The minimum value is 1. |
| `[compat]` | `min_host` | string | Minimum host version in strict semver format `x.y.z`. Omit this key for no minimum. |
| `[services]` | `required` | array of strings | IDs of services that the instrument needs, for example `["caliper.ui.v1"]`. |
| `[services]` | `optional` | array of strings | IDs of services that the instrument uses if present, for example `["caliper.log.v1"]`. |
<!-- END checked manifests library -->

The next keys describe the build, LibTorch compatibility and stored data.

<!-- by hand: Comments on InstrumentManifest in src/runtime/instrument_host/instrument_manifest.h name these additional keys. -->
| Section | Key | Type | Meaning |
|---|---|---|---|
| `[compat]` | `torch` | string | Exact libtorch version for instruments that link libtorch, for example `"2.5.1"`. |
| `[build]` | `sdk` | string | Version of Caliper SDK that built the instrument. |
| `[build]` | `ui_stack` | string | [UI-stack hash](sdk-package.md#ui-stack-hash) for this build. |
| `[data]` | `schema` | integer | Version of the stored data. The minimum value is 1. |

The string `[instrument].kind` defaults to `"library"`. The only other valid value is `"blueprint"` for an [instrument written as a blueprint](#blueprint-based-instruments).

The build writes both keys in `[build]`. The hash covers the ImGui version and the commits of ImGui, ImPlot, ImPlot3D and ImGuiFileDialog. It also covers `imconfig.h`, `caliper_imgui_config.h`, `caliper_imgui_draw.cpp`, and the UI stack definitions.

Notes:

- **Strict semver** means exactly three dot-separated numeric parts. Caliper App rejects `1.0` and `v1.0.0`.
- **Unknown keys and tables are ignored.** The app skips extra fields, such as `authors` or a whole `[future]` table. Thus manifests for newer schema revisions still load on older hosts.
- **A missing or malformed required field is a hard error.** The app lists the instrument as `FAILED` on the landing screen, under the manifest file name, and does not load it. The Inspector shows the reason.
- **`[services].required` is checked twice.** Caliper App checks this list before loading. After loading, it checks the `required_services` of the binary (the `.services` of the `CALIPER_INSTRUMENT` macro). The app refuses the instrument if the binary requires a service that the manifest omits and the app lacks. Keep the two lists the same.
- **`[compat].torch` must match exactly.** Caliper App refuses the instrument when the value differs from the libtorch version that the app provides, or when it provides no libtorch. `caliper_add_instrument(... TORCH)` writes the key into the built manifest. A value that is not a non-empty string is a manifest error. See [Instrument Versions and Requirements](../development/compatibility-and-epochs.md#instrument-versions-and-requirements).
- **The `[build]` table is written by the build, never by hand.** `caliper_add_instrument()` adds the table to a copy of the manifest beside the built library. It refuses a source manifest that already has the table ([Stamped Manifest](sdk-package.md#stamped-manifest)). Caliper App shows `sdk` in the Inspector and never compares it. A supplied `ui_stack` must be a nonempty string. The app compares it with its own UI stack hash when both values are present. See [Caliper SDK Version](../development/compatibility-and-epochs.md#caliper-sdk-version).
- **`[data].schema` versions the instrument's stored data.** Caliper App refuses an instrument whose schema is lower than the highest schema that opened its data folder. It never checks an instrument without the key. A value that is not an integer of at least 1 is a manifest error. See [Stored Data Versions](../development/compatibility-and-epochs.md#stored-data-versions).

## Blueprint-Based Instruments

An instrument written as a blueprint is a folder that holds its manifest and its blueprint, and no library. The blueprint is a TOML file of sources, panels, controls, state and a layout, in version 4 of the blueprint format (`caliper_blueprint = 4`). The manifest is the sole source of a blueprint instrument's ID because version 4 blueprints carry no `id` key. The builder's `instrument.save` command writes a blueprint-based instrument into a workspace as `instruments/<id>/<id>.caliper.toml` and `instruments/<id>/<id>.blueprint.toml`.

The Class Separation example keeps both files in `examples/mnist/instruments/class_separation/`. Its manifest names the blueprint in that folder.

```toml
--8<-- "examples/mnist/instruments/class_separation/class_separation.caliper.toml"
```

The keys have the same meaning as for a library instrument, with these differences:

<!-- BEGIN checked manifests blueprint -->
| Section | Key | Type | Meaning for `kind = "blueprint"` |
|---|---|---|---|
| `[instrument]` | `id` | string | Instrument ID. The same [rules](#instrument-ids) apply as for a library instrument. |
| `[instrument]` | `name` | string | Display name. It cannot be empty. |
| `[instrument]` | `version` | string | Instrument version in strict semver format `x.y.z`. |
| `[instrument]` | `kind` | string | The value must be `"blueprint"`. |
| `[instrument]` | `tag` | string | Category label for the Instruments table. |
| `[instrument]` | `summary` | string | One-line description for the Inspector. |
| `[instrument]` | `blueprint` | string | File name of the blueprint in the same folder as the manifest. |
| `[guide]` | `question` | string | Question that the instrument answers. |
| `[guide]` | `instruction` | string | Instructions for the user. |
<!-- END checked manifests blueprint -->

A blueprint manifest requires `id`, `name`, `version`, `kind` and `blueprint` in `[instrument]`. The `summary` and `tag` keys are optional.

The `blueprint` key must give a plain file name of at most 255 bytes. The name cannot be empty or equal to `.` or `..`. It cannot contain `/`, `\`, `:` or a control character.

The `[compat]` table and its `min_host` key are optional. If the compatibility version of Caliper App is below `min_host`, the app refuses the instrument.

A blueprint instrument has no library. Thus Caliper App refuses `[compat].abi_epoch`, `[compat].torch` and the `[build]` table. Only a library build writes `[build]`. The app refuses the `[services]` table because a blueprint instrument calls no service. A blueprint instrument stores no data of its own and gets no data folder. Thus the app refuses the entire `[data]` table, which includes the `schema` key.

Caliper App refuses keys that only a library can honor and does not ignore them. Thus a library manifest with `kind = "blueprint"` added by mistake is never taken for a blueprint-based instrument. A manifest without `kind`, or with `kind = "library"`, is an instrument with a library, and a `blueprint` key in it is an unknown key.

A blueprint names the version of the blueprint format that it needs with the key `caliper_blueprint`, written before its first table, as `caliper_blueprint = 4`. The app reads that line when it lists the instrument. It refuses a version that it cannot read (see [Refusal Messages](../reference/refusal-messages.md#blueprint-based-instruments)).

### Instrument Guides

A blueprint manifest can include a `[guide]` table. Its `question` key states the question that the instrument answers. The `instruction` key tells the reader how to use the instrument. The guide title comes from `[instrument].name`, which can differ from the blueprint title.

```toml
[guide]
question = "Which channel changed?"
instruction = "Select a channel to compare its signal with the previous step."
```

The loader reads the guide only if both values are nonempty strings. If either value is absent, empty or of a different type, the loader opens the instrument without a guide.

Caliper App shows the guide on the cover while the instrument loads. The cover uses the current manifest after a workspace rescan. For each MNIST instrument, the start screen shows the name and question. The instruction appears only on the cover.

When you create an instrument from a new blueprint, it starts without a guide. **Duplicate**, **Open as Copy** and **Save as Copy** keep the `[guide]` table of the original instrument. If **Save as Copy** cannot read the original manifest, the copy starts without a guide. When `instrument.save` overwrites an instrument, it keeps the guide in the target manifest.

The copy keeps its guide until you change or remove the `[guide]` table in the manifest of the copy. Caliper App has no control to change or remove the guide.

### Workspace Instrument IDs

A workspace names its instruments with workspace ids, `[a-z][a-z0-9_-]{0,63}`, which name their folders and files. A manifest id has no `_`. Thus `instrument.save` writes the manifest id `local.<id>`, with each `_` of the workspace id replaced by `-`. For example, the workspace instrument `loss_view` is the instrument `local.loss-view` in its folder `instruments/loss_view/`. The loader never compares the folder name with the manifest id.

A caller can name another manifest id with the `manifest_id` argument of `instrument.save`, for example `ai.caliperapp.circuit-trace`. The argument follows the rules of [Instrument IDs](#instrument-ids), and `instrument.save` refuses a manifest id that another instrument of the workspace has. An overwrite without `manifest_id` keeps the manifest id that the saved instrument has.

### Saved Instrument Commands

[Workspace Instrument Commands](../reference/mcp-commands.md#workspace-instrument-commands) lists the arguments of the commands in this section. The Copy dialog requests the occupied workspace IDs with `instrument.list {"include_occupied":true}`. These IDs include entries without a saved blueprint. The list, copy, rename, remove and save commands return [job IDs](../agents/run-control-and-events.md#command-jobs). Read the job events for the final results.

Use `instrument.copy {"from":"class_separation","id":"my_tour"}` to copy the saved blueprint and manifest in the same workspace. A title in the call sets the display name in both the blueprint and the manifest. Without a title, the copy keeps the source name. One Undo removes the copy.

The copy gets the manifest ID `local.my-tour` and uses the same pieces and run. The open document keeps its ID and its unsaved edits. Wait for the copy job to finish before you open the copy with `instrument.open {"id":"my_tour"}`.

Use `instrument.rename {"id":"my_tour","to":"digit_view"}` to change the workspace ID. The manifest ID stays the same. An open document follows the new path and keeps its edits. Copy and rename require an unused destination ID.

Use `instrument.remove {"id":"digit_view"}` to remove both saved files. If that instrument is open, the document stays open as an unsaved draft. Undo restores both file texts and attaches the draft to its folder again. Rename and remove refuse a folder that contains extra files.

Each of these three commands requires approval when an agent requests it. Each command supports undo and redo. Each command keeps its own undo record when the caller reuses a merge key. If the saved files change after a step, history refuses to replace the changed files.

Copy, rename, remove, and save require valid UTF-8 in both saved files. An agent’s overwrite approval covers the saved manifest, the saved blueprint, and the open draft. If any of them changes before the overwrite, the agent needs a new approval.

### Bundled Originals

When the app materializes a built-in or installed demo workspace, it refreshes the bundled files. It then writes their relative paths and SHA-256 digests to `.caliper-bundled-files.json`. An update replaces a bundled file only when the file still has its listed digest, or when it holds the new bundled bytes already because an earlier update stopped before it wrote the list. A file with other content is your change, and the update skips the instrument or piece version that holds it. The instrument folder determines protection even if a file changes on disk. Save, rename, and remove refuse a bundled original with `instrument.read_only`. Copy the original to an unused ID to keep your changes across demo launches.

Each row of `instrument.list` says whether the instrument is a bundled original, which is read-only, and whether it is open with unsaved edits. A workspace without the bundled file list treats its instruments as user files. An unreadable or invalid list prevents the session from listing or changing saved instruments.

An update of the app can remove an instrument from a demo. When you open the demo after the update, Caliper compares the folder of that instrument with the list. If the folder holds exactly the listed files, each with its listed digest, the folder is only a copy of bundled files, and Caliper deletes it. The files `.DS_Store`, `Thumbs.db` and `desktop.ini`, which a file browser writes, do not count as changes. Caliper deletes nothing if a file differs, if the folder has an extra file, a link or an entry that Caliper cannot read, or if Caliper cannot check the folder.

Caliper never shows a partial instrument. It first renames the folder to `instruments/.staging/caliper-removing-<id>`, which the instrument scan does not read, and checks it again. A folder that changed in that time moves back. Only then does Caliper delete the files that still have their listed digest. If the app stops in the middle, the next start of the app or the next publish of the demo resolves the folder in staging: a folder that matches its listed digests is deleted, and any other folder moves back to `instruments/<id>` as your own instrument. The list keeps the entries of the instrument until the delete has finished.

If you changed, added or removed a file in the folder before the update, the folder stays in place as your own instrument. When a demo opens, the Event Log shows each folder that Caliper deleted and each folder that stayed. At startup, Caliper logs staged removal results to standard error only. A workspace without the bundled file list deletes no folder.

Caliper records each deleted instrument as a member of the list named `.caliper-removed/<id>`, with the SHA-256 digest of the ID as its value. Older builds read this member as a file entry and ignore it. When a saved session restarts, a clean open blueprint of a renamed bundled original with no previews or edit history reopens on its successor. Otherwise, a clean blueprint of a deleted bundled original does not return, and Caliper removes its undo and redo steps. If you delete an instrument folder yourself, the open blueprint stays as an unsaved document that you can save again. Caliper removes the member when the folder exists again or when the demo has the instrument again.

### Blueprint Search Order

The loader looks for blueprint-based instruments in the folders of the [search order](../reference/cli.md#search-order), in two places:

- A manifest of kind `"blueprint"` directly in a searched folder, as for a library instrument. This is how `caliper check <folder>` takes the folder of one blueprint-based instrument.
- A manifest of kind `"blueprint"` one folder down, in `<folder>/<name>/`. This is how a workspace keeps its instruments.

Outside a workspace, the loader does not look at any other manifest one folder down, because library instruments are flat. It skips folders whose names start with `.` and folders that are symbolic links. It also skips the folders after the first 4096 in one searched folder.

Run `caliper install <folder>` to install a blueprint instrument into `<user instruments>/<stem>/`. The command copies `<stem>.caliper.toml`, its blueprint file, and any optional `assets/<stem>` folder.

A host with an open workspace also searches the workspace's `instruments/` folder, after the development folders and before the user instruments folder. A workspace is data that anyone may hand to the user, so that folder holds blueprint-based instruments only. Caliper App lists a library instrument manifest there, at any depth that the loader inspects, as refused and never opens its library.

The app applies size limits before it parses a manifest one folder down or in a workspace folder. It limits the manifest to 64 KiB and each dotted key to 32 parts. The blueprint file must be a regular file in the manifest's folder, not a symbolic link, and at most 512 KiB, the limit of the blueprint format. When it lists the instrument, the app reads only the first lines of the blueprint, up to `caliper_blueprint`. It parses and validates the whole blueprint when the instrument is launched or checked with `caliper check`.

## Instrument IDs

The `id` names the instrument's data folder (`data/<id>/` under the app-data root). Thus it has a form that is always a single, safe path component:

- Only lowercase letters, digits, `.` and `-` (`[a-z0-9.-]`).
- Dot-separated segments, none empty: no leading or trailing dot, no `..`.
- At most 128 characters.

`ai.caliperapp.mnist` is valid. `Dev.Example.App` (uppercase), `dev.example.my_app` (underscore), `dev/app`, `a..b` and `../../escape` are not. A manifest with an invalid id is listed as `FAILED` with the message `instrument.id is not a valid instrument id (lowercase reverse-DNS, [a-z0-9.-]): <id>` (see [Refusal Messages](../reference/refusal-messages.md#failed-messages)). Caliper App creates no data folder for it.

## Worked Example

The minimal manifest below is the one that the **Hello World** fixture instrument ships. The page embeds it from the source, so it cannot drift:

```toml
--8<-- "examples/hello_world/hello_world.caliper.toml"
```

See [Hello World](hello-world.md) for a full walk of this instrument, and [MNIST Example](mnist-example.md#manifest-and-build) for a LibTorch manifest with required and optional services.
