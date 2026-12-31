"""Publish real GPU slots for the offscreen Vulkan reader acceptance test."""

import argparse
from contextlib import suppress
import hashlib
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

sys.path.append(str(Path(__file__).resolve().parents[2] / "support"))
from app_wait import wait
from process_end import NOTICE_S, end_processes
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from platforms.desktop import NoGpu, slot_device


# Poll interval from sdk/python/tests/test_live_run.py.
POLL_INTERVAL_S = 0.01


def require(condition, message):
    if not condition:
        raise AssertionError(message)


class Reader:
    """The requests to the Vulkan reader. A wait ends with the reply or with the end of its output."""

    def __init__(self, process):
        self.process = process
        self.frame = self.last = None

    def state(self):
        return f"frame {self.frame}, last reply {self.last}"

    def request(self, message):
        output = self.process.stdout
        self.process.stdin.write(message.encode("ascii") + b"\n")
        wait("the reply of the Vulkan reader", lambda: select.select([output], [], [], 0)[0],
             lambda: select.select([output], [], [], NOTICE_S), self.state)
        line = output.readline()
        require(line.endswith(b"\n"), f"Vulkan reader closed stdout before replying: {self.state()}")
        self.last = line.split()
        return self.last

    def read_frame(self, name):
        """The first reply to `name` that is not "pending". The reader looks for the publication on each request."""
        def reply():
            answer = self.request(name)
            return None if answer == [b"pending"] else answer
        return wait("the frame of the Vulkan reader", reply, lambda: time.sleep(POLL_INTERVAL_S), self.state)


def publish_frame(caliper, session, reader, name, tensor, options):
    reader.frame = name
    previous = session.segment(name)
    old_slot, old_seq = previous.published() if previous is not None else (-1, 0)
    require(reader.request("") == [b"ready"], "Vulkan reader did not renew its heartbeat")
    require(caliper.show(tensor, name, rate=0, **options), f"{name}: GPU snapshot refused")
    segment = session.segment(name)
    require(segment is not None, f"{name}: no producer segment")
    if previous is not None:
        require(segment is previous and segment.claims() == (old_slot, -1),
                f"{name}: previous claim did not survive the update")

    reply = reader.read_frame(name)
    if previous is not None:
        require(reply == [b"held"] and segment.claims() == (segment.published()[0], old_slot),
                f"{name}: both frames must keep their claims through replacement")
        reply = reader.request("release")
    require(len(reply) == 7 and reply[0] == b"frame" and all(field.isdigit() for field in reply[1:]),
            f"{name}: invalid Vulkan frame reply")
    seq, slot, width, height, offset, payload_bytes = map(int, reply[1:])

    info = segment.info()
    require(0 <= slot < info["slot_count"] and (slot, seq) == segment.published(),
            f"{name}: renderer and producer publication differ")
    require(seq == old_seq + 1 and slot != old_slot and segment.slot_meta(slot)["seq"] == seq,
            f"{name}: expected a fresh slot publication")
    require(tuple(segment.shape) == tuple(tensor.shape) and (height, width) == tuple(tensor.shape[:2]),
            f"{name}: frame dimensions differ from producer layout")
    require(offset == info["slot_offsets"][slot]
            and payload_bytes == info["payload_bytes"] == tensor.nbytes
            and 0 <= offset <= info["segment_bytes"] - payload_bytes,
            f"{name}: frame range differs from producer layout")

    # Inspect the producer aliases as in sdk/python/tests/test_live_run.py.
    aliases = caliper._ROUTES.session().ring._views[name].slots[slot]
    for alias, offsets in ((aliases.payload, "slot_offsets"), (aliases.stats, "stats_offsets")):
        require(alias.device == tensor.device and alias.data_ptr() == info["host_ptr"] + info[offsets][slot],
                f"{name}: GPU tensor does not alias its shared slot")
    require(segment.claims() == (slot, -1), f"{name}: reader did not keep the current claim")
    require(session.stats()["views"][name]["viewer_seq"] == seq, f"{name}: stale viewer sequence")
    return segment, slot


def trained_output(device):
    import torch
    from caliper.examples import mnist

    defaults = mnist.build_parser().parse_args([])
    torch.manual_seed(defaults.seed)
    train, _, _ = mnist.load_mnist(defaults.data_dir, defaults.batch_size, defaults.test_batch_size)
    model = mnist.Net().to(device)
    optimizer = torch.optim.Adadelta(model.parameters(), lr=defaults.lr)
    images, targets = next(iter(train))
    images, targets = images.to(device), targets.to(device)
    optimizer.zero_grad(set_to_none=True)
    torch.nn.functional.nll_loss(model(images), targets).backward()
    optimizer.step()
    model.eval()
    with torch.no_grad():
        return model(images)


def exercise_reader(executable, caliper, session, device, frames, mnist_digest):
    command = [executable, caliper.live.data_root(), session.session, str(device.index)]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          bufsize=0) as process:
        reader = Reader(process)
        try:
            require(reader.request(mnist_digest) == [b"ready"], "Vulkan reader did not attach")
            held = {}
            for name, tensor, options in frames:
                held[name] = publish_frame(caliper, session, reader, name, tensor, options)
            require(reader.request("detach") == [b"detached"] and not session.attached(),
                    "Vulkan source did not detach")
            for name, (segment, slot) in held.items():
                require(segment.claims() == (slot, -1), f"{name}: claim lost with the source")

            # communicate sends EOF and collects the reader after its teardown checks.
            process.communicate()
            require(process.returncode == 0, f"Vulkan reader exited with status {process.returncode}")
        except BaseException:
            end_processes(process)
            raise

    state = session.stats()
    require(state["viewer_pid"] == 0 and state["viewer_heartbeat_age_s"] is None,
            "Vulkan reader did not detach")
    for name, (segment, _) in held.items():
        require(segment.claims() == (-1, -1), f"{name}: claim remained after detach")


def run(executable):
    import caliper
    import torch

    device = slot_device()
    output = trained_output(device)
    mnist_digest = hashlib.sha256(output.cpu().numpy().tobytes()).hexdigest()

    # tests/interface/test_live.cpp ramp_f32 and the offscreen in-place update case.
    width, height = 64, 48
    row = torch.tensor([x / (width - 1) for x in range(width)], dtype=torch.float32, device=device)
    ramp = row.repeat(height, 1)
    reverse = (1.0 - ramp) * 10.0
    # tests/interface/test_embed.cpp RGBA8 blit case.
    height, width, channels = 24, 40, 4
    indices = torch.arange(height * width * channels, device=device)
    image = (indices * 7 + 3).to(torch.uint8).reshape(height, width, channels)
    torch.accelerator.synchronize(device)

    frames = (
        ("mnist", output, {}),
        ("ramp", ramp, {"cmap": "viridis", "vmin": 0.0, "vmax": 1.0}),
        ("ramp", reverse, {"cmap": "magma"}),
        ("image", image, {}),
    )
    session = caliper.session(auto_launch=False)
    try:
        exercise_reader(executable, caliper, session, device, frames, mnist_digest)
    except BaseException:
        with suppress(Exception):
            caliper.close()
        raise
    caliper.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="caliper-vulkan-slot-", dir=Path.cwd()) as root:
        os.environ["CALIPER_DATA_DIR"] = root
        try:
            run(str(args.renderer.resolve()))
        except NoGpu as error:
            print(f"caliper_vulkan_slot_acceptance skipped: {error}")
            return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else 77
    print("caliper_vulkan_slot_acceptance passed")


if __name__ == "__main__":
    sys.exit(main())
