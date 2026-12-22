# Session Containers

A session container runs one [headless session](../reference/cli.md#headless-session) of Caliper App on a Linux machine with an NVIDIA GPU. The session draws into an offscreen canvas with Vulkan, and it needs no display. Each container has its own memory limit, data folder, port and access token. The image definition is in `tools/container/`. This page describes the image, the start and the end of a session, the security model and the memory that one session uses.

## Image

`tools/container/Dockerfile` builds the image from the repository in two stages. The build stage compiles `caliper` with the Vulkan renderer and the CUDA adapter, and it builds the Caliper Py wheel, as [Linux Training Build](setup-and-build.md#linux-training-build) describes. The session stage holds the app, the Vulkan loader, `tini`, and one Python 3.12 environment with PyTorch, TorchVision and Caliper Py. The Dockerfile states the reason of each pin beside it. Each base image is pinned by its digest, the Ubuntu packages by one snapshot of the Ubuntu archive, and the Python packages by their versions.

Build the image from the root of a checkout with initialized submodules:

```sh
docker build -f tools/container/Dockerfile -t caliper-session .
```

The build argument `JOBS` sets the number of compile jobs. On a shared machine, give it the number of cores that the build may use. The image does not hold the WebAssembly views of Caliper Web yet.

## Session Start

A session needs a data folder and a token file on the Linux machine. The data folder holds everything that the session keeps: the stores, `api.json`, the workspace and the folders of the managed runs. The token file holds the access token on one line, and it must belong to you with mode `0600`. This command starts one session:

```sh
docker run -d --name <name> \
  --gpus all --network host --user "$(id -u):$(id -g)" \
  --memory <limit> --memory-swap <limit> \
  -v <data folder>:/data \
  -v <token file>:/run/secrets/caliper-api-token:ro \
  caliper-session --api-port <port>
```

These options have these effects:

- `--gpus all` gives the container the GPU through the NVIDIA Container Toolkit. The image asks for the `compute`, `utility` and `graphics` capabilities. The `graphics` capability adds the Vulkan driver, which the renderer needs beside CUDA.
- `--network host` puts the session on the network of the Linux machine. The app listens only on `127.0.0.1:<port>`, as it does without a container. Thus the port is on the loopback interface of that machine, and no other machine can connect to it.
- `--user` runs the session with your user id. The files in the data folder then belong to you, and the session can read your token file.
- `--memory` and `--memory-swap` with the same value set the memory limit of the container and stop the use of swap past it. [Memory](#memory) gives the measured use of one session.
- The token file goes in read-only, and the app reads it with `--api-token-file`. Thus the token is not in the process list, the image, the environment or the container log. The container log holds no other token either. It names `api.json`, which holds the token for agents and the link of the blueprint page.
- `--api-port` sets the port. Two sessions on one machine need two ports. With `--api-port 0`, the app takes a free port and writes it to `api.json`.

The entry point is `tini`, which passes signals to the app and reaps orphan processes. The entry script sets the umask to `077`, thus each file of the session is private to you. Then it starts `caliper --headless --api` with the token file and the arguments of `docker run`.

To reach the session from a Mac, open an SSH tunnel with the same port on both ends, because Caliper API checks the port in the `Host` header:

```sh
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:<port>:127.0.0.1:<port> <host>
```

Then call [Caliper API](../agents/http-api.md) on `127.0.0.1:<port>` with your access token. An agent reads `api.json` in the data folder, and its token runs commands as origin `mcp`.

## Managed Runs

A managed run starts with `run.start`, and it waits for a card in the approval tray ([Managed Runs](../agents/managed-runs.md#review-cards)). A headless session has no tray. Thus only the mode Allow all of `agent-permissions.json` in the data folder lets an agent start a run in a headless session ([Permissions File](../agents/side-chat.md#permissions-file)). The runs use the Python environment of the image, which `CALIPER_RUN_PYTHON` names.

The home folder of the container is `/tmp`, thus the files that a run downloads there end with the container. To keep such files, mount a folder of the Linux machine for them. For the MNIST example, add `-v <MNIST folder>:/mnist -e CALIPER_MNIST_DATA_DIR=/mnist` to the start command.

## Session End

These events end a session container:

- `docker stop` sends SIGTERM to `tini`, which passes it to the app. The app ends in its normal order: Caliper API stops, the managed runs end, the session saves its checkpoint and the app removes `api.json`. Docker sends SIGKILL when the app has not ended after the stop timeout, 10 seconds by default.
- The app exits by itself, for example when the renderer cannot start. The container stops with the exit code of the app.
- A process passes the memory limit of the container, and the kernel ends it. If that process is a managed run, the run fails and the session continues. If it is the app, the container stops.
- `docker kill` ends every process at once. The session then starts from its last complete checkpoint.

A managed run never outlives its session. The model runner ends each run by its process group when the app closes, and Caliper Py ends a managed run whose app is gone.

## Security Model

The design assumes one Docker daemon for the machine. A member of the `docker` group can start a container with any host folder mounted, thus Docker documents that membership as equal to root access. As a result, containers on one daemon separate the faults and the resources of sessions, but not their users. People who share the daemon must trust each other.

Each container has its own process list, mounts and shared memory, thus one session cannot see the processes or the files of another. All sessions share the loopback interface of the Linux machine, thus only the access token keeps one session from the commands of another. All sessions also share the GPU and its memory.

For sessions of separate users, run one Docker daemon for each user in rootless mode. A rootless daemon gives the GPU to a container through a CDI specification that `nvidia-ctk cdi generate` writes. It applies memory limits when systemd delegates the memory controller of cgroup v2 to the user. The image stays the same. The start command changes, because a rootless daemon has its own network namespace. There, `--network host` does not give the loopback interface of the Linux machine. No test of this page ran with a rootless daemon.

## Memory

The number of sessions that one machine holds comes from a measurement of one session. The measurement reads the memory of the container cgroup (`memory.current` and `memory.peak`) for an idle session, for a session with an MNIST run and during that run. It also reads the GPU memory of each process with `nvidia-smi --query-compute-apps`, because on the unified memory of the NVIDIA GB10 a GPU allocation can stay outside the cgroup. The measurement has not run yet, thus this page gives no number.
