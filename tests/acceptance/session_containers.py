#!/usr/bin/env python3
"""Acceptance tests of session containers (docs/development/session-containers.md).

Each test starts containers of a built image with the start command of that page. The sessions run the
real MNIST script on the GPU. The tests wait for output lines, events and the end of a container, never
for a fixed time. They need Docker, the NVIDIA Container Toolkit and `ss`, and no Python package.

usage: session_containers.py --image <image> --work <dir> --memory <limit>
"""
from __future__ import annotations

import argparse
import http.client
import json
import os
from pathlib import Path
import secrets
import shutil
import stat
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
MNIST_SCRIPT = ROOT / "examples" / "mnist" / "mnist.py"
MNIST_DATA = Path(os.environ.get("CALIPER_MNIST_DATA_DIR", Path.home() / ".cache" / "caliper" / "mnist"))
# More epochs than any test waits for, thus a run ends only when the test ends it. A gamma of 1 keeps the
# schedule of the script constant, thus the learning rate changes only when a test sets it.
MNIST_ARGS = ["--mode", "app", "--device", "cuda", "--epochs", "1000000", "--gamma", "1"]
GROW_SCRIPT = """blocks = []
while True:
    blocks.append(bytearray(b"x") * (64 << 20))
"""
OPTIONS = argparse.Namespace()


def docker(*args: str) -> str:
    return subprocess.run(["docker", *args], check=True, stdout=subprocess.PIPE, text=True).stdout.strip()


class SessionContainer:
    """One session container with its own data folder, workspace and access token."""

    def __init__(self, name: str) -> None:
        root = OPTIONS.work / name
        self.data = root / "data"
        self.workspace = self.data / "workspace"
        self.workspace.mkdir(parents=True, mode=0o700)
        shutil.copy(MNIST_SCRIPT, self.workspace / "mnist.py")
        (self.workspace / "grow.py").write_text(GROW_SCRIPT)
        # A session with no window shows no card, thus an agent can start a run only in this mode.
        permissions = self.data / "agent-permissions.json"
        permissions.write_text(json.dumps({"version": 1, "modes": {"mcp": "allow_all"}}))
        permissions.chmod(0o600)
        self.given = {self.data, *self.data.rglob("*")}
        self.token = secrets.token_urlsafe(24)
        token_file = root / "api-token"
        token_file.touch(mode=0o600)
        token_file.write_text(self.token + "\n")
        MNIST_DATA.mkdir(parents=True, exist_ok=True)
        self.cursor = 0
        self.output = ""
        self.id = docker(
            "create", "--gpus", "all", "--network", "host", "--user", f"{os.getuid()}:{os.getgid()}",
            "--memory", OPTIONS.memory, "--memory-swap", OPTIONS.memory,
            "-v", f"{self.data}:/data", "-v", f"{token_file}:/run/secrets/caliper-api-token:ro",
            "-v", f"{MNIST_DATA}:/mnist", "-e", "CALIPER_MNIST_DATA_DIR=/mnist", "-e", "CALIPER_AGENT_OFFLINE=1",
            # The Docker daemon starts the container, thus it does not inherit the processors of this process.
            "--cpuset-cpus", ",".join(map(str, sorted(os.sched_getaffinity(0)))),
            OPTIONS.image, "--api-port", "0")

    def start(self) -> None:
        docker("start", self.id)
        self.log = subprocess.Popen(["docker", "logs", "--follow", self.id], stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True)
        for line in self.log.stdout:
            self.output += line
            if line.startswith("[api] Caliper API on "):
                break
        else:
            raise AssertionError("The session ended before Caliper API started:\n" + self.output)
        self.api = json.loads((self.data / "api.json").read_text())

    def stop(self) -> None:
        """Ends the container with docker stop and reads the rest of its log."""
        docker("stop", self.id)
        self.output += self.log.stdout.read()
        self.log.wait()
        self.log.stdout.close()

    def remove(self) -> None:
        docker("rm", "--force", self.id)
        if hasattr(self, "log") and not self.log.stdout.closed:
            self.log.wait()
            self.log.stdout.close()

    def log_text(self) -> str:
        return subprocess.run(["docker", "logs", self.id], check=True, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True).stdout

    def state(self, field: str) -> str:
        return docker("inspect", "--format", "{{.State." + field + "}}", self.id)

    def request(self, method: str, route: str, token: str, body: dict | None = None) -> bytes:
        client = http.client.HTTPConnection("127.0.0.1", self.api["port"])
        try:
            client.request(method, "/v0/" + route, None if body is None else json.dumps(body),
                           {"Authorization": "Bearer " + token, "Content-Type": "application/json"})
            reply = client.getresponse()
            text = reply.read()
            if reply.status != 200:
                raise AssertionError(f"{route} answered {reply.status}")
            return text
        finally:
            client.close()

    def command(self, command: str, **arguments: object) -> dict:
        """Runs one command as an agent does, with the token of api.json."""
        reply = json.loads(self.request("POST", "commands/" + command, self.api["token"], arguments))
        if not reply["ok"]:
            raise AssertionError(f"{command}: {reply['error']['code']}: {reply['error']['message']}")
        return reply["result"]

    def wait_run_event(self, **expected: object) -> dict:
        """Returns the next `run` event with these values. The end of a run ends the wait with a failure."""
        while True:
            reply = self.command("events.wait", kinds=["run"], cursor=self.cursor, follow=True, limit=1)
            self.cursor = reply["cursor"]
            for event in reply["events"]:
                if all(event.get(key) == value for key, value in expected.items()):
                    return event
                if event["change"] == "runner" and event["state"] in {"finished", "failed", "exited"}:
                    raise AssertionError(f"The run {event['run']} is {event['state']}: {event['error']}")

    def start_mnist(self) -> None:
        self.command("run.start", script="mnist.py", args=MNIST_ARGS, id="mnist")
        # The app reports this state when it is attached to the script and has read its parameters.
        self.wait_run_event(change="state", state="running")
        self.apply_rate(0.5)

    def apply_rate(self, rate: float) -> int:
        """Sets the learning rate and returns the training step at which the script applied it."""
        self.command("run.set_param", name="lr", value=rate)
        return self.wait_run_event(change="param", name="lr", value=rate)["step"]

    def processes(self) -> list[int]:
        """The processes of the container, by their ids on the machine."""
        return [int(pid) for pid in (self.cgroup() / "cgroup.procs").read_text().split()]

    def cgroup(self) -> Path:
        line = Path("/proc", self.state("Pid"), "cgroup").read_text().strip()
        return Path("/sys/fs/cgroup", line.split("::", 1)[1].lstrip("/"))


class OneSession(unittest.TestCase):
    """The privacy of one session while MNIST trains in it."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.session = SessionContainer("one")
        cls.addClassCleanup(cls.session.remove)
        cls.session.start()
        cls.session.start_mnist()

    def test_the_canvas_answers_a_capture(self) -> None:
        png = self.session.request("GET", "capture.png", self.session.token)
        self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))

    def test_the_app_finds_its_fonts(self) -> None:
        # The app names each font that it does not find on a line of this form, and then draws with another font.
        self.assertNotIn("[fonts]", self.session.log_text())

    def test_the_access_token_stays_in_its_file(self) -> None:
        shown = {"docker inspect": docker("inspect", self.session.id)}
        for pid in self.session.processes():
            shown[f"arguments of {pid}"] = Path(f"/proc/{pid}/cmdline").read_bytes().decode(errors="replace")
            shown[f"environment of {pid}"] = Path(f"/proc/{pid}/environ").read_bytes().decode(errors="replace")
        self.assertEqual([place for place, text in shown.items() if self.session.token in text], [])

    def test_the_container_log_holds_no_token(self) -> None:
        log = self.session.log_text()
        tokens = {"access token": self.session.token, "agent token": self.session.api["token"],
                  "viewer token": self.session.api["blueprint_url"].partition("?token=")[2]}
        self.assertTrue(all(tokens.values()))
        self.assertIn("[api] Caliper API on ", log)
        self.assertEqual([name for name, token in tokens.items() if token in log], [])

    def test_other_users_cannot_open_a_file_of_the_session(self) -> None:
        made = set(self.session.data.rglob("*")) - self.session.given
        self.assertIn(self.session.data / "api.json", made)
        modes = {path: path.lstat().st_mode for path in made}
        self.assertEqual([f"{stat.filemode(mode)} {path}" for path, mode in sorted(modes.items())
                          if not stat.S_ISLNK(mode) and mode & (stat.S_IRWXG | stat.S_IRWXO)], [])

    def test_every_port_is_on_the_loopback_interface(self) -> None:
        own = [f"pid={pid}," for pid in self.session.processes()]
        listeners = subprocess.run(["ss", "-H", "-l", "-t", "-n", "-p"], check=True, stdout=subprocess.PIPE,
                                   text=True).stdout.splitlines()
        addresses = {line.split()[3] for line in listeners if any(pid in line for pid in own)}
        self.assertIn(f"127.0.0.1:{self.session.api['port']}", addresses)
        self.assertEqual({address.rpartition(":")[0] for address in addresses}, {"127.0.0.1"})


class SessionEnds(unittest.TestCase):
    def started(self, name: str) -> SessionContainer:
        session = SessionContainer(name)
        self.addCleanup(session.remove)
        session.start()
        return session

    def test_a_stop_of_one_session_leaves_the_other(self) -> None:
        stopped, other = self.started("stopped"), self.started("other")
        stopped.start_mnist()
        other.start_mnist()
        before = other.apply_rate(0.25)

        stopped.stop()

        self.assertEqual(stopped.state("ExitCode"), "0")
        self.assertFalse((stopped.data / "api.json").exists())
        # A new rate reaches the script of the other session at a later step, thus that run still trains.
        self.assertGreater(other.apply_rate(0.125), before)

    def test_the_memory_limit_ends_the_run_and_not_the_session(self) -> None:
        session = self.started("limited")
        session.command("run.start", script="grow.py", id="grow")
        event = session.wait_run_event(change="runner", run="grow", state="failed")
        self.assertEqual(event["exit_code"], -9)   # the kernel ends a process past the limit with SIGKILL
        self.assertEqual(session.state("Running"), "true")
        session.start_mnist()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, help="the name or the id of a built image")
    parser.add_argument("--work", required=True, type=lambda text: Path(text).resolve(),
                        help="a folder for the data of the sessions, made new for each run")
    parser.add_argument("--memory", required=True, help="the memory limit of each container, as docker run takes it")
    parser.parse_args(namespace=OPTIONS)
    if OPTIONS.work.exists():
        shutil.rmtree(OPTIONS.work)
    unittest.main(argv=[sys.argv[0]], verbosity=2)
