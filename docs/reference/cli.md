# Caliper CLI

The `caliper` executable starts Caliper App and also takes subcommands, which make up Caliper CLI. There is no separate program, so there is one thing to install. The executable reads its command line before it opens a window. Every subcommand except `dev` runs without a window, and thus is safe in scripts and CI. Only `caliper` with no subcommand and `caliper dev` start the app. `serve` runs until you stop it, and the other subcommands exit when they finish.

## Usage

The table shows the commands in `caliper --help` for a build with the builder. The [demo commands](#caliper-demo) below give the options for each action.

<!-- BEGIN generated cli usage -->
| Usage |
|---|
| `caliper [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden] [--workspace <dir>]` |
| `caliper dev <folder> [--instruments <dir>]... [--url <link|->] [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--hidden] [--workspace <dir>]` |
| `caliper list [--instruments <dir>]... [--workspace <dir>]` |
| `caliper check <folder>` |
| `caliper install <folder|manifest>` |
| `caliper new <name> [<dir>]` |
| `caliper build <folder>` |
| `caliper info` |
| `caliper shot [--instruments <dir>]... --launch <id> [--size <W>x<H>] [--frames <N>] --out <file.png> [--api [--api-port <n>] [--api-token-file <file>] [--allow-control]] [--workspace <dir>]` |
| `caliper serve [--port <n>] [--token-file <file>] [--assets <dir>] [--allow-control]` |
| `caliper setup [--list] [--json]` |
| `caliper setup <feature>...` |
| `caliper setup --python` |
| `caliper setup --remove <feature>...` |
| `caliper demo [list | install <id> | update [<id>] | remove <id>] [--accept-license] [--no-models] [--json]` |
| `caliper <group> <verb> [--help] [--input-json <object>] [--async] [--api-token-file <file>]` |
| `caliper --help` |
<!-- END generated cli usage -->

With `--url -`, Caliper reads one stream link from non-interactive standard input.

Results go to standard output. Errors go to standard error and start with `caliper:`. Only [`caliper shot`](shot-and-serve-commands.md#caliper-shot) opens the metrics, data or artifacts store. It uses a temporary folder unless you set `CALIPER_DATA_DIR`. The commands `info`, `new` and `--help` create nothing in the app-data folder.

The commands `list` and `check` do not create a data folder. If an instrument declares a data schema, these commands read the schema stamp in its data folder. If `data/<id>/` exists, they can create `.caliper-data.lock` there. The lock orders the processes that write the stamp. The commands leave the stamp unchanged.

The command `install` copies files to the user instruments folder. Its source check can also create the schema lock.

## App Startup

`caliper` with no subcommand starts the app. It draws with Metal on macOS and Vulkan on Linux and Windows. The app has no fallback renderer. If the renderer cannot start, the app reports the reason and exits with 1. Only macOS and Windows include a notice about the lack of a fallback renderer.

The app also exits with 1 if you set `CALIPER_RENDERER=gl`. On Linux, the message tells you to unset the variable to use Vulkan. [Renderer Refusals](refusal-messages.md#renderer-refusals) gives the messages for each platform.

`--instruments <dir>`, or `--instruments=<dir>`, adds a development folder to the search. You may give it more than once, and the app searches the folders in the order given. It is accepted when starting the app and with `dev`, `list` and `shot`. With any other subcommand it is a usage error, and so is `--instruments` followed by an argument that starts with `--`, such as `--instruments --help`. The app ignores an argument that starts with `-psn_`, which Finder passes on older versions of macOS.

On macOS the app needs a desktop session, also with `--hidden`. When nobody is logged in at the screen, for example over SSH, the app prints `caliper: this process has no macOS desktop session ...` on standard error and exits with 1.

On Linux the app also needs a desktop session, even with `--hidden`. Caliper App checks for a display address that the GLFW build supports. X11 uses `DISPLAY`. Wayland can use an inherited socket, a display name or the default socket in `XDG_RUNTIME_DIR`. Without an address, the app reports the missing display on standard error and exits with 1. If an address exists, `glfwInit()` checks the connection.

`--url` attaches the app to a [Caliper Net](wire-protocol.md) stream as soon as it starts. It works as pasting the link into the attach pane does. The link is one of these:

- The page link `http://127.0.0.1:<port>/?token=<token>` that `caliper.serve()` prints.
- The stream link `ws://127.0.0.1:<port>/v3/stream?token=<token>` of a script or a hub.

The app opens on the stream's live page. If the link does not attach, the app stays on its landing page. The Event Log and standard error show the cause. Use `--url` once with `caliper` or `caliper dev <folder>`. See [Stream Links](../python/stream-links.md).

Use `--url -` or `--url=-` to keep the link out of process arguments. Caliper reads the first line from a pipe or redirected standard input. For a link in a private file, enter this command:

<!-- recipe -->
```sh
caliper --url - < <link-file>
```

If standard input is a terminal, or the line is empty or invalid, Caliper exits with code 2 before the app starts. Caliper reports a fixed error in each case.

`--url <link>` or `--url=<link>` takes the link as an argument. Each user of the computer can read the arguments of a process, thus use this form only on a computer that you do not share.

`caliper dev <folder>` starts the app with `<folder>` searched first, before any `--instruments` folders. The folder is usually an instrument's build folder, such as `build`, or its build output, `build/instruments` (see [Build Folders](#build-folders)). The `scanned` line in the Activity pane names the folder. If `<folder>` is not a folder, `dev` prints `caliper: not a folder: <folder>` and exits with 1 without starting the app. On macOS, return Home after a rebuild, then launch the instrument again. Its new host loads the rebuilt library. On Windows, quit and start `dev` again after each rebuild.

### SSH Stream Attachment

Start a loopback stream on the Linux host. For the MNIST example with CUDA, enter this command in a private terminal on that host.

<!-- recipe -->
```sh
python -m caliper.examples.mnist --mode app --device cuda
```

Find the HTTP page link after `or open` in the Linux terminal. Keep this link private. It gives the right to watch. To control the run from the Mac, use the link in the key `stream_url` of the [stream file](../python/stream-links.md#rights-of-a-link) on the Linux host instead. In a Mac terminal, replace both instances of `8765` with the port from the link. Replace `ssh.example.invalid` with your SSH host.

<!-- recipe -->
```sh
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:8765:127.0.0.1:8765 ssh.example.invalid
```

Keep the tunnel open. In a second Mac terminal, enter these commands in zsh or Bash.

<!-- recipe -->
```sh
(
  set +ax
  unset stream_link
  printf 'Stream link: '
  IFS= read -rs stream_link || exit
  printf '\n'
  builtin printf '%s\n' "$stream_link" | caliper --url -
)
```

At the prompt, paste only the link and press Return. The terminal hides the link, and the pipe passes it to Caliper. For a development folder, use `caliper dev <folder> --url -` at the end of the pipe.

Leave Caliper App and the SSH tunnel open. In the Mac browser, paste the same HTTP page link into the address bar and press Return. Caliper Web shows the same live run.

### Caliper API

`--api` serves [Caliper API](../agents/http-api.md), the HTTP interface to the app, on 127.0.0.1 while the app runs. The option works when you start the app and with `dev` and `shot`. With any other subcommand it is a usage error. `CALIPER_API=1` turns the HTTP interface on as `--api` does.

<!-- BEGIN generated cli api -->
| Option | Meaning |
|---|---|
| `--api` | Serve Caliper API. The process prints the address, your session token (or the name of your token file), and the Caliper Web link for blueprint-based instruments. A build without Caliper Web has no such link. At startup, the process tries to write the address, a token for outside agents, and the link to `api.json` in the app-data folder with owner-only permissions. It removes the file on exit. Caliper App reviews commands from outside agents. The app writes your session token to no file ([Command Origin](../agents/http-api.md#command-origin)). |
| `--api-port <n>` | The port, from 0 to 65535. The default is 7341, and 0 takes any free port. It needs `--api`, and you may give it once. |
| `--api-token-file <file>` | Read your session token from the first line of `<file>`, with the rules of `caliper serve --token-file`. A relative `<file>` starts from the working folder of the command. The process then prints the absolute path of the file, the name of the connection file for the Caliper Web link, and no token ([Token File](../agents/http-api.md#token-file)). For the app, `dev`, and `shot`, it needs `--api`, and you may give it once. [Session commands](#session-commands) take this option without `--api`. |
| `--allow-control` | The hub of the HTTP interface forwards viewer controls to the scripts, as `caliper serve --allow-control` does. It needs `--api`. It is off by default. `CALIPER_API=1` alone never turns it on. |
<!-- END generated cli api -->

`--api-port` also takes the form `--api-port=<n>`, and `--api-token-file` the form `--api-token-file=<file>`. `--api` takes no value. When the port is in use or the token file is not usable, the app starts without the HTTP interface and writes the reason to standard error and the Activity pane. In the same case `shot` exits with 1. A failed write of `api.json` stops neither of them: the process prints a warning, and outside agents cannot find the HTTP interface ([Connection File Failure](../agents/http-api.md#connection-file-failure)). With `--api`, SIGINT and SIGTERM end the frames of `shot` early, and it then writes its image as usual.

The **Open in browser** link carries a single-use launch code. The page exchanges the code for a [browser session](../agents/http-api.md#browser-session). If the code expires before the page opens, get a new link from the app.

### Workspace

The app, `caliper dev` and `caliper shot` hold one builder session for a workspace, a folder that the builder's commands act on. `--workspace <dir>`, or `--workspace=<dir>`, names the folder. If the option is absent, `CALIPER_WORKSPACE` names it when it is set and not empty. Otherwise the workspace is `workspace/` in the app-data folder, which `CALIPER_DATA_DIR` moves ([App-Data Folder](folders-and-environment.md#app-data-folder)). A relative path starts from the working directory.

The option is accepted when starting the app and with `dev`, `shot` and `list`. It needs a value and you may give it once. With any other subcommand it is a usage error. In a build without the builder (`CALIPER_WITH_BUILDER` off, the default on Windows), the option is still accepted. The app then reports the workspace as not opened. [Workspace](../builder/workspace.md) describes the session, the blueprint page and the command script.

### Hidden Window

`--hidden` is a testing aid. It runs the real app, with its renderer and its frame loop, but never shows its window. `CALIPER_HIDDEN=1` does the same. It is accepted when starting the app and with `dev`, and it takes no value. With any other subcommand it is a usage error. With `--api`, a test or an agent can drive the whole app through [Caliper API](../agents/http-api.md), captures included, with nothing on screen.

In this mode the app starts as the test binaries that open hidden windows do ([Testing](../development/testing.md#pixel-exact-graphics-suite)):

- On macOS the process has no Dock icon and no menu bar, and the system never activates it.
- The window is created invisible and unfocused. If anything makes it visible, the app hides it again at once and says so on standard error.
- On macOS the app draws its frames in a texture of its renderer and presents nothing to the window server.
- The app draws at most 60 frames in each second on every page, because no display paces the frames.
- The window is 1280 by 800 in screen coordinates on every display, unless `CALIPER_WINDOW_SIZE` sets another size. Thus captures have the same size everywhere, and the framebuffer is that size times the display's scale.
- The app reads and writes no `imgui.ini`, so every run shows the layout of a first run and the saved layout stays as it is.
- The app needs `CALIPER_DATA_DIR` because a hidden app never uses your own app-data folder. Without the variable it stops before it creates anything, prints `caliper: the hidden app (--hidden) has no data folder of its own ...` on standard error and exits with 1 ([App-Data Folder](folders-and-environment.md#app-data-folder)).
- SIGINT and SIGTERM close the window as a click on its close button does, so full teardown runs and the app removes `api.json`. `CALIPER_EXIT_AFTER` works as usual.
- `CALIPER_TEST_UI` sends mouse and key input to the live page or the blueprint page. With `--url`, a test attaches the hidden app to a stream and drives its run bar and its views as a person does.
- `CALIPER_TEST_APPROVALS` names a file of decisions on the approval cards, such as `approve panel.create mcp` ([Host Variables](folders-and-environment.md#host-variables)). A test thus approves or denies an agent's held request as the person does.

The hidden app also accepts `CALIPER_TEST_BLUEPRINT_UI`, `CALIPER_TEST_OPEN_URL`, and `CALIPER_AGENT_TEST_SCRIPT`. Both the hidden app and `caliper shot` accept `CALIPER_COMMAND_SCRIPT`. See [Folders and Environment](folders-and-environment.md) for the purpose of each variable.

At start-up the app prints one line to standard error. It says that the window is not shown, and gives its visibility, its focus, whether the background policy holds and the framebuffer's size:

<!-- output: Caliper App at startup with --hidden. -->
```text
[hidden] the window is not shown (visible 0, focused 0, background policy 1, framebuffer 2560x1600)
```

## Search Order

The app, `caliper dev`, `caliper list` and `caliper shot` search these folders, in this order:

1. The development folders: the `dev` folder, then the `--instruments` folders in the order given.
2. The folders in `CALIPER_INSTRUMENT_PATH`, separated by `:` (`;` on Windows), in the order given.
3. The user instruments folder: `CALIPER_USER_INSTRUMENTS_DIR` when it is set and not empty, otherwise `instruments/` under the app-data folder.
4. The shipped instruments folder beside the executable. Inside `Caliper.app` on macOS, Caliper App searches `Contents/PlugIns/` when that folder exists. Otherwise it searches `instruments/` beside the executable.

The same folders, and the folders one level down, hold [blueprint-based instruments](../instruments/manifest.md#blueprint-search-order). The app, `caliper dev`, `caliper shot` and `caliper list` also search the `instruments/` folder of the builder's workspace ([Workspace](#workspace)) between items 2 and 3. The workspace is the folder of `--workspace`, else of `CALIPER_WORKSPACE`, else `workspace/` in the app-data folder. They only read it, so a workspace that is not open yet is not created.

Caliper App resolves each development folder from items 1 and 2 as [Build Folders](#build-folders) describes. It searches a folder named twice once, at its first position, and skips empty entries. When several folders hold copies of one instrument id, the app loads the highest version that passes every check. At equal versions it loads the copy found first, and the other copies that pass are `SHADOWED`. [Several Copies of One Instrument](../development/compatibility-and-epochs.md#several-copies-of-one-instrument) states the rule, and [Folders and Environment](folders-and-environment.md) gives the folders on each platform.

## Build Folders

`caliper_add_instrument()` puts an instrument's library and manifest in the `instruments/` folder of its build folder. You can name the build folder itself, because a development folder with no manifest (`<stem>.caliper.toml`) of its own stands for its `instruments/` subfolder when that subfolder holds one. This applies to the `dev` folder, the `--instruments` folders, the folders in `CALIPER_INSTRUMENT_PATH`, and the folders given to `check` and `install`. A folder that holds a manifest of its own is used as given, even when it also has an `instruments/` subfolder. The user instruments folder and the `instruments/` folder beside the executable are always used as given.

## Subcommands

Two other pages describe the subcommands:

- [Instrument Commands](instrument-commands.md) covers `caliper list`, `caliper check`, `caliper install`, `caliper new`, `caliper build` and `caliper info`.
- [Shot and Serve Commands](shot-and-serve-commands.md) covers `caliper shot` and `caliper serve`.

### `caliper setup`

Manages optional Python features in the private Python environment of a packaged install ([Installation](../introduction/installation.md#feature-setup)). Without operands or with `--list`, `setup` probes the runtime folder, Python interpreter, `caliper`, `caliper.agent`, `uv`, and all four features, then prints their status.

<!-- BEGIN generated cli setup -->
| Option | Meaning |
|---|---|
| `--list` | Prints the status of the managed Python environment and optional features. Takes no operands and no value. |
| `--python` | Prints the path of the managed Python executable and exits with 0, or exits with 1 when no private environment exists. Cannot combine with `--list`, `--json`, `--remove`, or feature names. |
| `--json` | Prints the status report from `setup` or `setup --list` as a single JSON object. Takes no operands and no value. |
| `--remove` | Uninstalls the selected feature packages from the private environment and keeps packages that other installed features still need. Needs at least one feature name and takes no value. Cannot combine with `--list`, `--python`, or `--json`. |
<!-- END generated cli setup -->

Pass feature names (`torch`, `examples`, `interp`, or `notebook`) to install optional stacks into the private environment with `uv`. Pass `caliper setup --remove <feature>...` to uninstall optional stacks from the private environment. Removal uninstalls the packages of each named feature, and it keeps packages that other installed features still need. If you remove `torch`, Caliper also removes `examples` and `interp` because both depend on PyTorch. Output from `uv` streams directly to standard output and standard error. `setup --list` and `setup --python` create nothing in the app-data folder.

`setup` exits with 0 on success and 2 for an unknown feature, no feature name with `--remove`, a bad option combination, or extra operands. It exits with 1 when no private Python environment or `uv` binary exists, when installation or removal fails, or on Windows ([Windows Limits](#windows-limits)).

### `caliper demo`

Lists, installs, updates, and removes Caliper demos from the command line ([Installation](../introduction/installation.md#demo-setup)). Without an action or with `list`, `demo` prints every built-in and external demo with its status.

<!-- BEGIN generated cli demo_actions -->
| Command | Meaning |
|---|---|
| `caliper demo [list] [--json]` | Lists every built-in and external demo with its status and location. Creates nothing in the app-data folder. |
| `caliper demo install <id> [--accept-license] [--no-models] [--json]` | Installs an external demo in `<runtime>/demos/<id>/` after you accept the license. |
| `caliper demo remove <id> [--json]` | Deletes the external demo folder `<runtime>/demos/<id>/`. |
| `caliper demo update [<id>] [--accept-license] [--no-models] [--json]` | Moves one installed external demo to the commit that the active Caliper version pins. Updates every installed external demo when you omit `<id>`. |
<!-- END generated cli demo_actions -->

`caliper demo` accepts three options:

<!-- BEGIN generated cli demo_options -->
| Option | Meaning |
|---|---|
| `--accept-license` | Accepts the license terms of the demo and its models without an interactive prompt. Applies to `install` and `update` and takes no value. |
| `--no-models` | Stops after repository checkout and environment setup, before model downloads start. Applies to `install` and `update` and takes no value. |
| `--json` | Prints the command result as a single JSON object on standard output. Takes no value. |
<!-- END generated cli demo_options -->

Caliper App includes built-in demos such as `mnist`. The `examples` feature supplies their Python dependencies (`caliper setup examples`). To find external demos such as `circuit-trace` and `stable-diffusion`, go to **Demos** on **Home**. For a demo that is not ready, the page shows the command to run: `caliper setup` with the missing features, or `caliper demo install` with the demo ID.

Caliper installs external demos in `<runtime>/demos/<id>/`. The managed runtime (`<runtime>`) can be part of the installation, for example `<prefix>/share/caliper/`, or the [app-data folder](folders-and-environment.md#app-data-folder). Caliper App keeps the workspace in `<app_data>/demos/<id>/workspace/`. The variable `CALIPER_DATA_DIR` moves the app-data folder.

Each external demo folder holds three isolated subdirectories. `repo/` holds the demo repository at the commit that Caliper pins. `venv/` holds a virtual environment that `uv` builds with Caliper Py and the demo dependencies. `models/` stores model weights and caches. The paths for `HF_HOME` and `TORCH_HOME` are `models/hf` and `models/torch`, respectively.

`caliper demo remove <id>` deletes the repository, virtual environment and cached models. The command removes nothing while an app has the demo open. If the managed runtime is separate from app data, the workspace and its files stay in app data. If the managed runtime is the app-data folder, the command deletes the workspace too.

External demos require explicit license acceptance before installation or update starts. In an interactive terminal, `caliper demo` displays the license notice and asks for confirmation before it downloads code or weights. Pass `--accept-license` in scripts or CI to accept the terms without a prompt. Pass `--no-models` to stop after repository checkout and environment setup, before model downloads start. `caliper demo update` moves an installed external demo to the commit that the active Caliper version pins.

`demo` exits with 0 on success. It exits with 1 when a demo action fails, when a required tool is absent, or when you decline a license prompt. It exits with 2 when the command line has an invalid action, option, or operand.

### `caliper --help`

Prints the usage to standard output and exits with 0. `-h` and `help` do the same.

## Session Commands

With the builder, Caliper CLI reads the [command table](mcp-commands.md).
Use `caliper <group> --help` for the verbs and `caliper <group> <verb> --help` for the arguments.
For example, `caliper instrument list` sends `instrument.list` to Caliper App through [Caliper API](../agents/http-api.md).

Each flag keeps the argument name.
Use `--name value` for text or a number and `--name` or `--no-name` for a boolean.
Use JSON for lists and objects.
To supply all arguments together, use `--input-json` with one JSON object.

Caliper CLI finds the app through `api.json`.
The access token comes from `--api-token-file` first, then from `CALIPER_API_TOKEN`.
Without either, the CLI uses the agent token in the file and opens a private connection for review.
Commands for the person require the access token.

The verb waits for the decision in Caliper App and for the job result.
Use `--async` for the initial reply, which includes the job number for a job.
The CLI writes the JSON result to standard output.
On failure, it writes the code and message to standard error and exits with 1.

## Exit Codes

<!-- BEGIN generated cli exit_codes -->
| Code | Meaning |
|---|---|
| 0 | Success. |
| 1 | A check failed, nothing was found, or a file operation failed. The app and `dev` also exit with 1 when the renderer cannot start or `CALIPER_RENDERER=gl` is set. `build` also exits with 1 when CMake, a compiler, or Caliper SDK is absent or the build fails. `dev` exits with 1 when its folder is not a folder. `shot` exits with 1 when its instrument cannot launch, enters quarantine, cannot draw offscreen, or when Caliper API cannot listen or cannot use its token file. `serve` exits with 1 when it cannot listen or cannot use its token file or assets folder. `setup` exits with 1 when no private Python environment or `uv` binary exists or when installation or removal fails. `demo` exits with 1 when a demo action fails, when a required tool is absent, or when you decline a license prompt. On Windows, `serve`, `build`, `setup`, `demo`, `--api` and `--url` exit with 1 before anything starts ([Windows Limits](#windows-limits)). A test or hidden run that would use your own app-data folder exits with 1 too: the hidden app, and `shot` in a test run, without `CALIPER_DATA_DIR` ([App-Data Folder](folders-and-environment.md#app-data-folder)). |
| 2 | The command line is wrong. Causes are an unknown command or option, a missing or extra operand, and `--instruments`, `--url`, `--api`, `--api-port`, `--api-token-file`, `--hidden` or `--workspace` with a subcommand that does not take it. More causes are `--url` without a link or given twice, `--workspace` without a folder or given twice, `--api-token-file` without a file or given twice, and `--api-port`, `--api-token-file` or `--allow-control` without `--api` when starting the app, `dev` or `shot`. Others are an option of `shot`, `serve`, `setup` or `demo` with another subcommand, `setup --remove` without a feature name, an unknown `setup` feature name, `--python` with `--list`, `--json` or `--remove`, operands with `setup --list`, `setup --python` or `setup --json`, an invalid `demo` action or option combination, a missing or unusable value of `--launch`, `--out`, `--size` or `--frames`, a port out of range, a URL given to `install`, and a name that `new` cannot use. For an unknown command or option and for wrong operands, the usage follows the error on standard error. |
<!-- END generated cli exit_codes -->

## Windows Limits

The Windows build refuses `caliper serve`, `caliper build`, `caliper setup`, `caliper demo`, `--api`, and `--url` before anything starts. That refusal applies to `--api` when you start the app and with `dev` or `shot`. Caliper prints one error line, such as `caliper: caliper demo is not available on Windows`, and exits with 1. A wrong command line is still a usage error with exit code 2. `CALIPER_API=1` is ignored on Windows, and a line on standard error says so. Every other subcommand behaves as this page describes.

## Environment Variables

<!-- BEGIN generated cli environment -->
| Variable | Effect |
|---|---|
| `CALIPER_INSTRUMENT_PATH` | Adds development folders after the `--instruments` folders. A build folder in it stands for its `instruments/` subfolder, as [Build Folders](#build-folders) describes. Read when starting the app, and by `dev`, `list` and `shot`. |
| `CALIPER_USER_INSTRUMENTS_DIR` | Replaces the user instruments folder, for the app, `dev`, `list`, `install` and `shot`. |
| `CALIPER_DATA_DIR` | Moves the app-data folder, which includes the stores, `imgui.ini`, `data/`, `live/` and `demos/`. It also moves `instruments/` unless you set `CALIPER_USER_INSTRUMENTS_DIR`. The commands `list` and `check` can create `.caliper-data.lock` only in an existing instrument data folder. The commands `info`, `new`, `demo list` and `--help` create nothing there. If you set this variable, `shot` keeps its stores and the instrument data here. Otherwise, `shot` uses a temporary folder. |
| `CALIPER_DEMO_CATALOG` | Replaces the bundled demo catalog with the JSON file at the given path, for `demo` and Settings. |
| `CALIPER_CHROMELESS` | `1` draws the instrument page without the page bar, the status bar and the jobs tray, in the app and in `shot`. |
| `CALIPER_HUB_FILE` | Replaces the path of the hub file that `serve` writes, `hub.json` in the app-data folder, when it is set and not empty. |
| `CALIPER_API_TOKEN` | Supplies the access token for [session commands](#session-commands) when you omit `--api-token-file`. |
| `CALIPER_API` | `1` serves [Caliper API](../agents/http-api.md) as `--api` does when you start the app and with `dev` and `shot`. Windows ignores this variable ([Windows Limits](#windows-limits)). |
| `CALIPER_HIDDEN` | `1` runs the app with its window never shown, as `--hidden` does: a testing aid (see [Hidden Window](#hidden-window)). |
| `CALIPER_WORKSPACE` | Sets the [workspace](#workspace) for the app, `dev`, `list`, and `shot` when the variable is nonempty and you omit `--workspace`. |
| `CALIPER_COMMAND_SCRIPT`, `CALIPER_COMMAND_RESULTS` | A file of commands that the hidden app (`--hidden`, with the app or `dev`) or `shot` runs through the builder session once its workspace is open, and the file that receives their results: a testing and demo aid (see [Command Script](../builder/workspace.md#command-script)). A visible app ignores them. |
| `CALIPER_SDK_DIR` | The prefix of the installed Caliper SDK that `build` uses when this variable is set and not empty. |
| `CALIPER_CMAKE` | The cmake that `build` runs, when it is set and not empty. |
| `CALIPER_LOGIN_SHELL` | Controls startup login-shell environment loading on macOS: `auto` (default, loads when `SHLVL` and `TERM` are unset), `1` to force, or `0` to skip. |
<!-- END generated cli environment -->

[Folders and Environment](folders-and-environment.md) lists every variable that Caliper App reads.
