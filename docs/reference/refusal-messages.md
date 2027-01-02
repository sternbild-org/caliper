# Refusal Messages

Before Caliper App loads any instrument code, it runs a pure **negotiation** check on the manifest and its capabilities. See [Manifest](../instruments/manifest.md) and [Instrument ABI](../instruments/instrument-contract.md) (epoch 4). If the instrument is incompatible, the app refuses it, runs no instrument code, and displays one message below on the landing screen.

The checks run in this fixed order: **Instrument ABI epoch → minimum host version → UI-stack hash → libtorch version → required services → data schema**. See [Compatibility and Epochs](../development/compatibility-and-epochs.md). The first check that fails wins, and Caliper App shows only one message. These strings are contractual, and the loader and the landing screen reuse them verbatim.

## Registered Codes

A refusal code identifies a problem. The [Refusal Codes](refusal-codes.md) page gives a summary for each code. The message templates in the next sections use braces for values that Caliper supplies at run time.

For example, the missing service message can start with a code and end with a service ID. In a blueprint diagnostic, `{code}` identifies the error and `{message}` gives the details.

<!-- BEGIN generated refusals app.launch_refused app.instrument_process_service blueprint.unknown_source -->
| Code | Registry Summary |
|---|---|
| `app.launch_refused` | The instrument status prevents launch, or the previous host for this instrument still needs cleanup. |
| `app.instrument_process_service` | The library requires a service that the instrument process cannot supply. |
| `blueprint.unknown_source` | A derived source, panel, entity, or control names a source ID absent from the blueprint. |
<!-- END generated refusals app.launch_refused app.instrument_process_service blueprint.unknown_source -->

## Negotiation Refusals

<!-- by hand: No declaration pairs each negotiation check with its message template and placeholders. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| `Built for ABI epoch {instrument_epoch}; this host speaks {host_epoch} — check for an instrument update.` | The `abi_epoch` of the instrument differs from the epoch of Caliper App. | Install an instrument build for this epoch, or update Caliper App. |
| `Requires host compatibility version {min_host} or newer; this Caliper App has {host_version}.` | The manifest sets `min_host`, and Caliper App has an older host compatibility version. The comparison is numeric. An empty `min_host` sets no floor. | Update Caliper App to a release whose host compatibility version is at least `{min_host}`. |
| `Built against UI stack {instrument_ui_stack}; this host uses {host_ui_stack} — rebuild the instrument against this host's SDK.` | The `[build].ui_stack` key in the manifest differs from the UI-stack hash of Caliper App. The check runs only when both exist. | Rebuild the instrument against the Caliper SDK of this app. |
| `Built against libtorch {instrument_torch}; this host provides {host_torch}.` | The `[compat].torch` key in the manifest differs from the libtorch version of Caliper App. | Install an instrument build for `{host_torch}`, or use a Caliper App build that provides `{instrument_torch}`. |
| `Built against libtorch {instrument_torch}; this host provides no libtorch.` | The manifest sets `[compat].torch`, and Caliper App has no libtorch. | Use a Caliper App build with libtorch `{instrument_torch}`. |
| `Requires a capability this host doesn't have: {service_id}.` | A service in the manifest's `required` array is not vended by this host. `{service_id}` is the **first** missing service in declaration order. | Use a host that provides `{service_id}`, or an instrument build that does not require it. Optional services never cause a refusal. |
| `app.instrument_process_service: Requires a capability this host doesn't have: {service_id}.` | On macOS and on Linux with Vulkan, the manifest or library descriptor requires an unknown service. The app refuses the instrument before `create()` runs. | Remove the unknown service id, or update Caliper if a newer version provides that service. Rebuild the instrument and manifest together. |
| `Stored data is schema {stored}; this instrument reads schema {instrument}.` | The manifest's `[data].schema` is lower than the schema that a newer instrument version stored in the data folder. An instrument without the key is never checked. | Install an instrument version with a schema of at least `{stored}`. |

Placeholders in `{braces}` are filled at runtime. `{min_host}` and `{host_version}` are host compatibility versions, semver strings such as `0.6.0`. A host compatibility version is not the Caliper version that the start screen shows. `{service_id}` is a service id such as `caliper.jobs.v1`. `{instrument_torch}` and `{host_torch}` are libtorch versions such as `2.5.1`. `{instrument_ui_stack}` and `{host_ui_stack}` are the first 12 characters of each UI-stack hash. The epoch and schema placeholders are integers.

Caliper records the highest data schema that opened `data/<id>/` in the file `.caliper-data.toml` in that folder. `launch()` checks this stamp again before it opens the library. If the stamp rose after the scan, the instrument gets the same message and the same `Refused` status. The instrument host raises the stamp before `create()` and `initialize()` run.

The required-services check also runs inside `launch()`. After `dlopen` and descriptor checks, the loader compares the binary `required_services` list (from `.services` in `CALIPER_INSTRUMENT`) with the instrument host services. A missing service gives the same message and the same `Refused` status before `create()` runs. This catches a manifest whose `required` list omits a service that the binary needs. On macOS and on Linux with Vulkan, this check runs in the instrument host, and the app adds `app.instrument_process_service` to an unknown-service refusal.

## Loader Statuses

After an instrument passes negotiation, the **loader** finds the binary, calls `dlopen`, checks the descriptor against the manifest, and runs the lifecycle under the crash guard. On macOS, this loader runs in `caliper-instrument-host`. The Linux app with Vulkan also uses a child process. Hosts without a process factory run the loader in process. Failures can also include a `Refused` status after the loader checks services in the binary descriptor.

- **Failed**: The instrument is broken, but Caliper App works normally. Causes are a bad manifest, a missing or unloadable binary, a descriptor that contradicts its manifest, or a lifecycle hook that returned an honest "no". The instrument can launch again after the cause is fixed.
- **Quarantined**: The instrument faulted, its process exited, or a job that it submitted faulted. A native fault is a signal (SIGSEGV, SIGBUS, SIGFPE or SIGILL, including a stack overflow) or a C++ exception that escapes an entry point. The loader never calls the faulted instance again.

On macOS and on Linux with Vulkan, the instrument host reports the fault and exits. The Inspector offers **Restart** after the app reaps the process and both service workers finish. Restart starts a new host and loads the current library from disk. This rule applies after every fault, thus a rebuilt library needs no app restart.

What happens next in an in-process host depends on the kind of fault:

- **After a C++ exception**: The process is unharmed. The loader keeps the instance, uncalled, and a host with an Inspector offers Restart. Restart runs the old instance's `cleanup()` (if its `initialize()` succeeded) and `destroy()`, both guarded. Then it launches a fresh instance in the same process. If no Restart comes, the loader makes the same two calls when it closes. Restart reuses the loaded library, so a rebuilt dylib needs a host restart.
- **After a signal**: Memory may be corrupt. The loader abandons the instance and calls neither `cleanup()` nor `destroy()`. The instance stays until the process ends, and the dylib stays mapped. The instrument stays quarantined until the instrument host restarts, and Caliper App on Windows says `restart Caliper to reload`. Every Windows SEH exception counts as a signal, even a C++ throw that MSVC cannot unwind through Instrument ABI.

`scan()` is manifest-first and never calls `dlopen`. Thus Caliper App decides parse, missing-binary, and negotiation results before any instrument code runs. On macOS and on Linux with Vulkan, the app's scan makes these decisions before it starts an instrument host. Everything from `load failed` downward happens only inside `launch()`, which starts the instrument host on macOS and on Linux with Vulkan.

A copy can also be **Shadowed**. For each id in the current list, the loader gives priority to active copies and copies that still own a child process. Other candidates must be `Ready`. Within a priority group, the loader compares the three version components as signed integers and prefers the higher version. Ties follow the [search order](cli.md#search-order), then the file path within a folder. Each other `Ready` copy becomes `Shadowed`, with the text `Version {version} in {folder} is used instead.` Caliper App never launches a shadowed copy, and the status bar excludes it from the instrument count. A refused or failed copy keeps its own reason.

### Failed Messages

<!-- by hand: The manifest parser and loader have no shared declaration of failure messages and placeholders. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| _(manifest parser text, passed through verbatim)_ | `scan()` could not parse `<stem>.caliper.toml`. The TOML is malformed, or a required field is missing or invalid. | Fix the manifest as the message says. See [Manifest](../instruments/manifest.md). |
| `manifest missing [instrument] table` | The manifest has no `[instrument]` table. | Add the `[instrument]` table. |
| `instrument.kind is not a string` | `instrument.kind` is present and not a string. | Set `instrument.kind` to `"library"` or `"blueprint"`. |
| `instrument.kind is not "library" or "blueprint": {word}` | `instrument.kind` names an unknown kind. | Use `"library"` or `"blueprint"`. |
| `manifest missing instrument.id` | `instrument.id` is absent or empty. | Set `instrument.id`. |
| `instrument.id is not a valid instrument id (lowercase reverse-DNS, [a-z0-9.-]): {id}` | The `id` breaks the [id rules](../instruments/manifest.md#instrument-ids): a character outside `[a-z0-9.-]`, an empty segment, or more than 128 characters. | Rename the instrument to a lowercase reverse-DNS id, and use the same id in the descriptor. |
| `manifest missing instrument.name` | `instrument.name` is absent or empty. | Set `instrument.name`. |
| `manifest missing instrument.version` | `instrument.version` is absent or has a type other than string. | Set `instrument.version`. |
| `instrument.version is not strict semver x.y.z: {version}` | `instrument.version` is not three numeric parts. | Use strict semver `x.y.z`. |
| `manifest missing instrument.blueprint, the blueprint file of a kind = "blueprint" instrument` | `instrument.blueprint` is absent for `kind = "blueprint"`. | Set `instrument.blueprint` to the blueprint file name. |
| `instrument.blueprint is not a plain file name in the instrument's folder: {file}` | `instrument.blueprint` contains a path separator or invalid characters. | Use a plain file name in the instrument's folder. |
| `compat.abi_epoch does not apply to a kind = "blueprint" instrument, which has no library` | `compat.abi_epoch` is present for `kind = "blueprint"`. | Remove `compat.abi_epoch`. |
| `compat.torch does not apply to a kind = "blueprint" instrument, which has no library` | `compat.torch` is present for `kind = "blueprint"`. | Remove `compat.torch`. |
| `[build] does not apply to a kind = "blueprint" instrument, which has no library` | `[build]` is present for `kind = "blueprint"`. | Remove `[build]`. |
| `[services] does not apply to a kind = "blueprint" instrument, which calls no service` | `[services]` is present for `kind = "blueprint"`. | Remove `[services]`. |
| `[data] does not apply to a kind = "blueprint" instrument, which keeps no data of its own` | `[data]` is present for `kind = "blueprint"`. | Remove `[data]`. |
| `[compat] is not a table` | `compat` is present in a `kind = "blueprint"` manifest and is not a table. | Make `[compat]` a table, or remove it. |
| `manifest missing [compat].abi_epoch` | A library manifest has no `[compat]` table, or `compat` is not a table. | Add a `[compat]` table with `abi_epoch`. |
| `manifest missing or invalid [compat].abi_epoch (integer >= 1)` | `[compat].abi_epoch` is absent, not an integer, or below 1. | Set `[compat].abi_epoch` to an integer of at least 1. |
| `compat.min_host is not strict semver x.y.z: {min_host}` | `[compat].min_host` does not have three numeric parts. | Use strict semver `x.y.z`. |
| `compat.torch is not a non-empty string` | `[compat].torch` is present and is empty or not a string. | Set `[compat].torch` to a non-empty version string, or remove it. |
| `build.ui_stack is not a non-empty string` | `[build].ui_stack` is present and is empty or not a string. | Rebuild the instrument with the Caliper build rules, or remove the invalid key. |
| `data.schema is not an integer >= 1` | `[data].schema` is not a positive 32-bit signed integer. | Set `[data].schema` to an integer of at least 1. |
| `manifest unreadable: {path}` | Caliper App could not read the manifest file at `{path}`. | Confirm that the manifest is a readable regular file. |
| `instrument id is not path-safe: {id}` | The loader's own id check, made before it builds the data folder path. The parser refuses the same ids first. | Rename to a valid lowercase reverse-DNS id. |
| `instrument binary not found next to {manifest_filename}` | `scan()` found the manifest but no sibling library. The loader looks for `<stem>` and `lib<stem>` with the platform extension (`.dylib`, `.so` or `.dll`) beside `<stem>.caliper.toml`. | Put the compiled library next to its manifest, named after the manifest's stem. |
| `load failed: {dlerror}` | `dlopen` or `LoadLibrary` failed at `launch()`: a corrupt image, a wrong architecture, or an unresolved dependency. `{dlerror}` is the OS loader's text. | Rebuild the instrument for this platform and architecture, and resolve its dependencies. |
| `Could not create an instrument process.` | The configured process factory returned no session. No library was opened. | Check that `caliper-instrument-host` is beside the app, then launch again. |
| `missing export caliper_instrument_descriptor` | The library does not export the required symbol. It is usually not an instrument library, or it was built without `CALIPER_INSTRUMENT` or `CALIPER_EXPORT`. | Build with the Caliper SDK `CALIPER_INSTRUMENT` macro, or export the descriptor by hand. |
| `descriptor missing or truncated` | The descriptor getter returned NULL, or `struct_size` is smaller than this host's `CaliperInstrumentDescriptor`. | Rebuild against the current Caliper SDK headers. |
| `descriptor ABI epoch disagrees with manifest` | The compiled-in `abi_epoch` differs from the manifest's epoch. | Rebuild the binary and manifest together against one Instrument ABI epoch. |
| `descriptor id disagrees with manifest` | The descriptor's `id` is NULL or differs from the manifest's `id`. | Make both ids identical. |
| `descriptor version disagrees with manifest` | The descriptor's `version` is NULL or differs from the manifest's `version`. | Set the same version in both and rebuild. |
| `descriptor function table incomplete` | One of the required `api` entry points (`create`, `destroy`, `initialize`, `frame`, `cleanup`) is NULL. | Provide all five functions. The `CALIPER_INSTRUMENT` macro wires them. |
| `could not lock the data schema in {data_dir}` | The manifest declares `[data].schema`, and Caliper App could not lock `.caliper-data.lock` in `{data_dir}`. | Confirm that the data folder is writable and unlocked, then try again. |
| `could not record the data schema in {stamp_path}` | The manifest declares `[data].schema`, and Caliper App could not write the stamp in the data folder. No entry point ran. | Make the data folder writable. |
| `create() returned null` | `create()` ran cleanly but returned no instance. | Return a valid instance, or report the real error from `initialize()`. |
| `initialize() returned false` | `initialize()` ran cleanly but reported failure. The loader calls `destroy()` on the instance. | Check the instrument's logs for the reason. |

### Quarantined Messages

<!-- by hand: No declaration maps lifecycle and job faults to message templates and fault details. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| `crashed in create(): {fault}` | The instrument faulted inside `create()`. The instance never existed, so nothing needs cleanup. | Fix the constructor path, then restart. |
| `crashed in initialize(): {fault}` | The instrument faulted inside `initialize()`. After a signal, `destroy()` is not called. After an exception, Restart calls `destroy()` but not `cleanup()`. | Fix the init path, then restart. |
| `crashed in frame(): {fault}` | The instrument faulted during `frame()`. The loader never calls `frame()` again. | Fix the per-frame path, then restart. |
| `crashed during teardown: {fault}` | The instrument faulted in `cleanup()` or `destroy()`. Teardown stops. After an exception in `cleanup()`, Restart makes the `destroy()` call that is still owed. | Fix the teardown path, then restart. |
| `crashed in background job "{label}": {fault}` | A job that the instrument submitted through `caliper.jobs.v1` faulted or threw. See [`caliper.jobs.v1`](../instruments/services/caliper-jobs-v1.md). The loader quarantines the instrument before the next `frame()` or at teardown. A `frame()` that already runs finishes. An in-process host permits restart after a throw, but not after a signal. | Fix the job function, then restart. On macOS and on Linux with Vulkan, select Restart for a new process. |
| `crashed while restarting: {fault}` | The guarded `cleanup()` or `destroy()` of the old instance faulted during an in-process Restart. After a throw from `cleanup()`, a later Restart tries `destroy()` again. | Fix the teardown path. After a signal, restart the instrument host. |
| `A job of the previous instance still runs.` | An in-process Restart started while a background job of the previous instance still ran. The instrument stays `QUARANTINED`. | Wait for the background job to finish, then select Restart again. |

`{fault}` gives the crash guard description. On POSIX, the signal texts are `SIGSEGV (invalid memory access)`, `SIGBUS (bad memory alignment/mapping)`, `SIGFPE (arithmetic fault)`, `SIGILL (illegal instruction)` and `signal`. For a C++ exception, the guard reports `C++ exception: <what()>` or `C++ exception (non-std type)`.

`{label}` is the label of the job. `{dlerror}`, `{manifest_filename}`, `{id}` and `{stamp_path}` name the OS loader message, the scanned manifest file, the manifest's `instrument.id` and the `.caliper-data.toml` file.

On macOS and on Linux with Vulkan, Restart starts a new instrument host after any of these faults. In an in-process host, Restart follows the exception and signal rules under [Loader Statuses](#loader-statuses).

### Process Messages

These messages describe the instrument host on macOS and on Linux with Vulkan. The app remains responsive after each one. Select Restart after the app reaps the old host and both service workers finish.

<!-- by hand: No declaration maps instrument process states to messages and status values. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| `{reason}` | The renderer in the instrument process could not start. The row shows the reason from [`HostRenderer::start_error()`](#renderer-startup). | Correct the cause and select Restart. |
| `Instrument process exited ({status}).` | The instrument host exited without a more specific fault. `{status}` is the process status. | Inspect the instrument host log, fix the cause, and select Restart. |
| `Instrument process exited during cleanup ({status}).` | The instrument host exited with a nonzero status during Home or quit cleanup. | Inspect the cleanup path. Select Restart if the instrument remains in the catalog. |
| `The instrument process disconnected.` | The frame socket closed or failed while the app sent a request. | Select Restart. Report the fault if the instrument did not initiate the disconnect. |
| `The instrument process was stopped.` | The person used Stop or `app.stop_instrument`. | Select Restart to open the instrument again. |
| `The previous instrument process is still closing.` | The previous host for this instrument still needs cleanup. The Event Log records a refused launch from the Instruments list. The HTTP API can return this message with status `409`. | If the old host still runs, you can use Stop in the Inspector. Launch again after cleanup. |
| `Waiting for instrument cleanup.` | Caliper App started teardown for an active instrument host, and the row shows `CLOSING` while cleanup runs. | Wait for cleanup to finish, or use Stop in the Inspector if cleanup stalls. |

!!! note
    The Instruments section omits shadowed copies with the `Demo` tag. Other rows can show `CLOSING`, `REFUSED`, `FAILED`, `QUARANTINED` or `SHADOWED` in the Status column. When you select the row, the Inspector's Status field shows the exact `status_text` from the tables above, and **Launch** is disabled. On macOS and on Linux with Vulkan, the Inspector offers **Restart** after process cleanup. An in-process host offers Restart after an exception or asks for a host restart after a signal.

    The Event Log shows `launch failed` with the reason, `QUARANTINED`, `restart`, and `restart failed`. The landing screen reads the statuses every frame, so a quarantine during a session shows at once.

## Blueprint-Based Instruments

An [instrument written as a blueprint](../instruments/manifest.md#blueprint-based-instruments) has no library. Thus it has no `dlopen`, no descriptor and no lifecycle hook, and it is never `QUARANTINED`. The loader lists it as `READY`, `REFUSED`, `FAILED` or `SHADOWED`, and it picks among copies of one id by the same rule as for library instruments.

The loader makes only cheap checks when it lists a blueprint-based instrument, in this order: the manifest parses, the id is path-safe, the blueprint file passes the file checks, the `caliper_blueprint` line is read, then `min_host`, the blueprint runtime and the blueprint format version pass. The first failure wins. The manifest messages are the parser's, and they include the keys a `kind = "blueprint"` manifest refuses. The full validation runs at launch and in `caliper check`, and its first error becomes the instrument's reason.

### Blueprint Refusals

<!-- by hand: No declaration pairs blueprint compatibility checks with their message templates. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| `Requires host compatibility version {min_host} or newer; this Caliper App has {host_version}.` | The manifest sets `[compat].min_host`, and Caliper App has an older host compatibility version. | Update Caliper App. |
| `Requires the blueprint runtime, which this build of Caliper does not have.` | This Caliper App build omits the builder (`CALIPER_WITH_BUILDER=OFF`, the default on Windows). | Use a Caliper App build with the builder. |
| `Written in blueprint format {blueprint_version}; this host reads blueprint format {host_version} — update Caliper to open it.` | The `caliper_blueprint` version is newer than the version that Caliper App reads (`4`). For an earlier unread version (`{blueprint_version} < {host_version}`), the message ends after `{host_version}.` | Open the instrument with a matching Caliper or update the blueprint to `caliper_blueprint = 4`. |
| `A workspace holds blueprint-based instruments only; a library instrument is installed in the user instruments folder.` | A library instrument's manifest is in the open workspace's `instruments/` folder or one folder below it. The loader never opens its library. | Install it with `caliper install`, and keep the workspace for blueprint-based instruments. |

### Blueprint Failures

<!-- by hand: No declaration lists the file error templates and the optional parts of each blueprint diagnostic. -->
| Message Template | Cause | Remedy |
|------------------|---------------|------------|
| `blueprint file {blueprint} not found next to {manifest_filename}` | The file that `instrument.blueprint` names is not in the manifest's folder. | Put the blueprint beside its manifest, or correct `instrument.blueprint`. |
| `blueprint file {blueprint} is a symbolic link; an instrument's blueprint is a regular file in its folder` | The blueprint is a symbolic link. The loader never follows a link, so a blueprint cannot lead out of its folder. | Replace the link with the file. |
| `blueprint file {blueprint} is not a regular file` | The blueprint's name is a folder or another kind of file. | Put the blueprint file there. |
| `blueprint file {blueprint} is larger than 512 KiB` | The blueprint exceeds the blueprint format's limit. | Make the blueprint smaller. |
| `blueprint file {blueprint} has no line caliper_blueprint = <version> before its first table` | No top-level `caliper_blueprint` key comes before the first table header. | Start the blueprint with `caliper_blueprint = 4`, as the builder writes it. |
| `blueprint file {blueprint} has a caliper_blueprint that is not a decimal integer` | The value of the version line is not a decimal integer. | Write a decimal integer. |
| `manifest is larger than 64 KiB` | A manifest one folder down, or in the workspace's folder, exceeds 64 KiB. | Shorten the manifest. |
| `manifest has a dotted key of more than 32 parts` | Such a manifest has a dotted key of more than 32 parts. The loader refuses it before it parses the file. | Shorten the key. |
| `{blueprint}:{line}:{column}: {code}: {message}` | The blueprint fails the full validation. The text is the blueprint library's first error, with its place, its stable code (such as `blueprint.unknown_source`) and its sentence. Without a known place it reads `{blueprint}: {code}: {message} (at {path})`. | Fix the blueprint as the message says. `caliper check <folder>` prints every error and warning. |

`{blueprint}` is the blueprint file name. `{blueprint_version}` and `{host_version}` are blueprint format versions, and Caliper App reads version `4`. `{line}` and `{column}` count from 1.

Caliper App opens a valid blueprint on the [Blueprint Page](../builder/workspace.md#blueprint-page). The instrument stays `ACTIVE` while the page shows it.

`InstrumentLoader::launch()` loads C++ shared-library instruments only. For a blueprint, a direct call checks the file only if the status is `READY`. The call returns false. If validation fails, the status changes to `FAILED`. A valid blueprint keeps the `READY` status and gets this `status_text` value.

`An instrument written as a blueprint opens as a page, which this version of Caliper does not draw yet.`

## Renderer Refusals

Caliper has [no fallback renderer](../instruments/rendering.md#no-fallback-renderer). These refusals occur before Caliper loads an instrument.

### Renderer Selection

`CALIPER_RENDERER=gl` requests the removed OpenGL renderer. `core_select_renderer()` checks this request before it selects the default renderer. If the build includes neither Metal nor Vulkan, no native renderer is available.

<!-- by hand: No declaration pairs renderer requests and platform conditions with refusal messages. -->
| Condition | Message After the Prefix |
|---|---|
| `CALIPER_RENDERER=gl` on Linux with Vulkan | `CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it to use Vulkan on Linux` |
| `CALIPER_RENDERER=gl` on macOS, on Windows or in a build without a native renderer | `CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it, and Caliper draws with Metal on macOS and Vulkan on Windows` |
| The build includes neither Metal nor Vulkan, and the request is not `gl`. | `this platform has no renderer: Caliper draws with Metal on macOS and Vulkan on Windows` |

A space separates each prefix from the message. Caliper App (`caliper` and `caliper dev`) adds the prefix `caliper:`. `caliper shot` adds `caliper: shot cannot draw offscreen:`. Both write to standard error and exit with code 1. In the Caliper C++ view part, `caliper_core_create` adds `caliper_core_create:`, logs the refusal and returns `NULL`. Without a log callback, the core writes the message to standard error with the additional prefix `[embed]`.

### Renderer Startup

`renderer_start_refusal()` in `src/runtime/renderer/renderer_factory.cpp` supplies the message after the prefix. On Linux with Vulkan, the message ends after the cause. On macOS and Windows, the message includes the notice about Dawn. Caliper has no Dawn fallback renderer.

<!-- by hand: No declaration specifies the prefixes and message templates for each entry point and platform. -->
| Entry Point | Message Template |
|---|---|
| Caliper App on Linux with Vulkan | `caliper: the Vulkan renderer could not start ({reason})` |
| `caliper shot` on Linux with Vulkan | `caliper: shot cannot draw offscreen: the Vulkan renderer could not start ({reason})` |
| Caliper C++ on Linux with Vulkan | `attach_canvas: the Vulkan renderer could not start ({reason})` |
| Caliper App on macOS or Windows | `caliper: the {renderer} renderer could not start ({reason}), and there is no fallback renderer until the WebGPU fallback through Dawn lands` |
| `caliper shot` on macOS or Windows | `caliper: shot cannot draw offscreen: the {renderer} renderer could not start ({reason}), and there is no fallback renderer until the WebGPU fallback through Dawn lands` |
| Caliper C++ on macOS or Windows | `attach_canvas: the {renderer} renderer could not start ({reason}), and there is no fallback renderer until the WebGPU fallback through Dawn lands` |

Caliper App and `caliper shot` write to standard error and exit with code 1. `caliper_core_attach_canvas` returns `0`, and `caliper_core_last_error` gives the message. The core stays usable.

`{renderer}` is `Metal` on macOS and `Vulkan` on Windows. `HostRenderer::start_error()` gives `{reason}`. Examples include `no Metal device`, `no Vulkan loader`, `no Vulkan device with a graphics queue` and `ImGui's Metal backend did not start`. If GLFW cannot create the window, the app supplies `GLFW could not create a window`.

### Linux Vulkan Examples

With `CALIPER_TEST_RENDERER_FAIL=1`, the renderer fails before device access. `caliper_core_last_error` gives this message after the canvas fails to attach.

<!-- output: caliper_core_last_error after canvas attachment fails. -->
```text
attach_canvas: the Vulkan renderer could not start (CALIPER_TEST_RENDERER_FAIL=1 made its start fail)
```

With `CALIPER_RENDERER=gl`, the log callback receives this message at core creation.

<!-- output: caliper_core_create log callback. -->
```text
caliper_core_create: CALIPER_RENDERER=gl asks for the OpenGL renderer, which was removed; unset it to use Vulkan on Linux
```
