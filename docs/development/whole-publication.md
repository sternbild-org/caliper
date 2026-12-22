# Whole Publication

This page lists each place where a second process, a second thread or a scripted driver can observe a thing that another party makes: a file, an object in a shared list, and a control. [State Changes and Threads](code-conventions.md#state-changes-and-threads) in Code Conventions gives the rule. A thing becomes visible in one step, after it is complete, through one mechanism for each kind of thing.

## Files

A file that a second process reads appears through a write to a new file in the same folder and a rename over the target. POSIX defines the rename as one atomic step. Thus a reader opens the old file or the new file, and never a part of either.

### File Helper

`caliper::write_whole_file` in `src/protocol/platform/whole_file.h` is the one helper in C++. It sits in the first layer, thus each layer, each command line tool and the SDK sources can use it. It creates `.<name>.<16 hexadecimal digits>.tmp` beside the target with an exclusive create that follows no link, writes the content, and renames the new file over the target. If an error stops the rename, the helper leaves the target as it was and removes the new file. The helper takes no lock. A writer that reads, merges and writes holds its own lock around the call, and a job calls the helper at its commit point.

The writer chooses one of two durabilities for each kind of file, and it states the reason at the call:

- **Process.** The file is whole for each reader, with no flush to the disk. This form is for content that a crash of the machine makes useless, such as the port and the token of a running process.
- **Disk.** The file is on the disk when the call succeeds. The helper syncs the new file before the rename and the folder after it, as LevelDB does for its `CURRENT` file. On macOS the sync is `F_FULLFSYNC`, because `fsync` there does not make the drive write its cache. This form is for data of a person, such as a document or a checkpoint. The frame thread always uses process durability because a disk sync delays the frame.

If the folder sync fails after the rename, the helper reports an error. A reader that opens the target then sees the new file. A machine crash can restore the old folder entry.

`FileAccess::owner` creates the new file with mode 0600 on POSIX. The mode applies at creation, thus no other user can open private content before the rename. A reader that has the old file open keeps the old content after the rename. A link at the target is replaced, and the destination of the link does not change. A writer that must refuse a link checks before the call. The function `settings_destination` resolves the link for a file that a person edits. On POSIX, `write_whole_file_at` in `whole_file_posix.h` writes relative to a folder that the caller holds open, such as the pinned parent folder of a workspace file.

On Windows, the rename follows `std::fs::rename` of the Rust standard library. It calls `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING` first. When that call is refused because a reader holds the target open, it renames the new file with POSIX semantics through `SetFileInformationByHandle`. That form replaces a file that a reader opened with delete sharing, and the reader keeps the old content. A reader that opened the file without delete sharing still blocks the rename. Then the write returns the error, and the old file stays whole. The helper does not try again, because no wait can know when that reader closes the file.

`write_whole_file` in `sdk/python/caliper/_whole_file.py` is the same helper in Caliper Py, with the same steps and the two durabilities. It is a module of the lowest layer of Caliper Py, thus each module, Caliper AI and the interpretability package can import it. It imports only the standard library, because a child process of the app imports it before PyTorch. On Windows its rename is `os.replace`, which a reader without delete sharing blocks in the same way.

A crash between the creation and the rename leaves the hidden new file in the folder. The owner of an app folder can call `remove_old_stages` when it opens the folder. The function removes only regular files with the exact name format and a modification time before the process started. The app checks the workspace, checkpoint, blobs, loaders, tensors and settings folders. It leaves export folders and the destinations of linked settings alone.

### Deferred Publication

In C++, a writer can use `WholeFile` to separate the write from the rename. The writer fills the stream, then calls `finish` to close the file before a store commit. The call to `publish` replaces the target. The call to `publish_new` refuses an existing target. The destructor removes an unpublished file. The function `publish_new_entry` also accepts a staged folder.

In Caliper Py, the context of `WholeFile` removes an unpublished file. The writer can keep a lock on its file descriptor across publication. On POSIX, `publish_new` links the new file to an unused name. Windows uses a rename that refuses an existing name. The function `publish_new_directory` refuses an existing folder, even if the folder is empty.

The C++ function `read_whole_file` reads through one handle and refuses data above the limit of the caller. It serves the API and run files, settings, permissions, recent workspaces, demo receipts, workspace documents and loader files. The workspace reader also checks the size before it opens the file. It refuses a replacement with a different size. On Windows, the handle permits a rename while the reader has the old file open.

### File Kinds

The table lists each kind of file that one process writes and another process reads, with the present way to write it.

| Kind | Writer | Readers | Publication |
|---|---|---|---|
| Caliper API file `api.json` and agent API files | `AppApi` through `write_hub_file` (`src/protocol/net/hub.cpp`) | Caliper MCP (`src/agent/mcp/api_file.cpp`), the agent sidecar (`sdk/python/caliper/agent/caliper_api.py`), test drivers | Helper, process durability, owner access. Each reader reads once. |
| Hub file `hub.json` | `caliper serve` through `write_hub_file` | `sdk/python/caliper/_net.py`, the hub tests | Helper, process durability, owner access |
| Stand-in `api.json` | `write_api_file` (`src/core/session/platform/command_server_posix.cpp`) | As the Caliper API file | Helper, process durability, owner access. A second publication replaces the complete record. |
| Run link file `link.txt` | Caliper C++ (`sdk/cpp/src/run_impl.cpp`), Caliper Py (`sdk/python/caliper/_managed.py`) | `ModelRunner` | Helper, process durability, owner access |
| Model checkpoints | `sdk/python/caliper/_managed.py` | The next run, `ModelRunner` | Helper, disk durability, owner access |
| Inline chat settings and first launch state | `src/app/builder/agent_settings.cpp` | The next app | Helper, process durability. Only the settings writer follows a link. |
| Side chat settings | `src/app/builder/chat_pane.cpp` | The next app | Helper, process durability |
| Recent workspaces | `src/app/pages/recent_workspaces.cpp` | The next app | Helper, process durability, under the lock file |
| Agent permissions | `write_agent_permissions` (`src/core/commands/permissions.cpp`) under a lock file | Each session that opens a workspace | Helper, process durability, owner access, under the lock file. The writer follows a link and keeps the lock beside the link. Readers compare a stamp of the file. |
| Desktop settings | `DesktopSettings` (`src/app/shell/desktop_settings.cpp`) | A second app, an editor of the person | Helper, process durability. The writer follows a link and checks the revision before publication. A first save refuses an existing file. |
| Session checkpoint and its blobs | `write_file_atomic` (`src/core/session/util.cpp`) | The next session of the workspace | Helper, disk durability. The next publication removes unused blobs. |
| Workspace documents | `write_regular` and `copy_regular` (`src/core/workspace/workspace_files.cpp`) | The session, the instrument host, the blueprint page | Helper relative to the pinned parent folder. Document jobs use disk durability. Demo files, stage markers, load durations, the last demo and run output use process durability. |
| Loader files and run manifests | `write_text_atomic` (`src/core/loaders/store.cpp`) | The loader store, the Python loader | Helper, disk durability |
| Derived tensors | `LoaderStore` (`src/core/loaders/store.cpp`) | The data store | Helper, disk durability. The writer closes each stage before the store commit and publishes it after the commit. |
| Artifact blobs | `ArtifactStore::put` (`src/core/stores/artifact_store.cpp`) | Instruments through host services | Helper, process durability, before the index row that names the blob |
| PNG exports | `export_write_png_atomic` (`src/core/stores/export_service.cpp`) | Tests, the person | Helper, process durability |
| Instrument data stamp | `raise_data_schema_stamp` (`src/runtime/instrument_host/instrument_loader.cpp`) under a lock file | The instrument loader | Helper, process durability, under the lock file, with one read back |
| Initial instrument files | `caliper new` in `src/cli/cli.cpp` | The instrument loader | Helper, process durability |
| Demo receipts `demo.json` and `env.sh` | `src/cli/cli_demo.cpp` | The app | Helper, process durability |
| Instrument installation | `caliper install` in `src/cli/cli.cpp` | The instrument loader | The helper publishes each complete entry at an unused name. |
| Piece versions | `write_workspace_piece` in `src/core/session/piece_commands.cpp` | The workspace | The helper publishes a folder after each file closes. A version cannot replace another version. |
| Viewer dumps | Caliper Viewer (`src/runtime/live/viewer_main.mm`) | Tests | Helper, process durability. The `.json` file comes last and names the update that the other file holds. |
| Model capability cache | `ProbeCache` (`sdk/python/caliper/agent/capabilities.py`) | The next agent sidecar | Helper, process durability, owner access |
| Torch verification stamp | `mark_torch_verified` (`sdk/python/caliper/_load_stages.py`) | The next run | Helper, process durability. A lost stamp costs a new probe. |
| Run record | `src/compute/live/live_shm.h`, the producer | The live client, the session list | Private new file. The first write is a link that does not replace, and later writes rename. A file lock proves the owner. |
| Stream record | `StreamFile` (`sdk/python/caliper/_net.py`) | The session list | Helper, process durability, owner access. On Linux the writer holds both locks until publication. |
| Feature index | `sdk/python/caliper/interp/_index_build.py` | `sdk/python/caliper/interp/_index.py` | The helper publishes a private folder and refuses an existing index. |

Some files need no rename, because their reader starts after the writer ends or reads only whole lines:

- **Sequential files.** The Python loader writes its outputs, `manifest.json` and `error.json` directly. The app reads them after the loader process ends. Test drivers write their decisions and marker files before the reader looks for them.
- **Append files.** The command journal, the load log, the frame log, the run output and the approvals file of a test grow by one line for each write. The newline marks a line complete, and each reader keeps a half last line until its newline arrives.
- **Shared memory.** A producer writes a segment in place and stores its magic word last, with release order. A reader checks the magic word and the generation counter.

## Shared Lists

An object enters a shared list, a registry or a callback list after its construction ends. Then no second thread can reach a part of the object that does not exist yet. These entries happen inside a constructor today, and each one holds only because of the order of the statements in that constructor:

| Shared List | Object | Entry |
|---|---|---|
| Callbacks of `MemoryPressureMonitor` | `Hub::Impl` | Constructor of `Hub` (`src/protocol/net/hub.cpp`), after the constructor of `Hub::Impl` |
| Callbacks of `MemoryPressureMonitor` | `AppSession::Impl` | Both constructors of `AppSession::Impl` (`src/app/builder/app_session.cpp`), as the last statement |
| Routes of `caliper._controls`, its wait hooks, the ports of programs | `ControlsPort` | `ControlsPort.attached` (`sdk/python/caliper/_net_controls.py`), after the constructor |
| Accept loop of the Python server | `NetServer` | Constructor of `NetServer` (`sdk/python/caliper/_net.py`), before its controls port |
| Lock descriptors for a fork | `LockFd` | Default constructor of `LockFd` (`src/compute/live/live_shm.h`), under the registry mutex |

## Driver Actions

The scripted drivers of the hidden app act on a control by its name in the item table of the last frame. No event and no item record carries the enabled state of a control. The live driver (`src/runtime/live/live_ui_driver.h`) clicks a disabled control with no effect and continues. The blueprint driver (`src/app/builder/blueprint_ui_driver.h`) reports an error when ImGui marks the hovered item as disabled. Playwright waits for the enabled state of a DOM element before it acts.
