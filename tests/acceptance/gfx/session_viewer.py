"""Check two complete publications from a live MNIST session on a hidden GPU surface."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from vulkan_slot import open_producer, require, trained_output


def receive(lines, prefix):
    for line in lines:
        print(line.rstrip(), flush=True)
        if line.startswith("[caliper-viewer] error:") or re.search(r" errors=[1-9]", line):
            raise AssertionError(line)
        if line.startswith("[caliper-viewer] " + prefix):
            return line
    raise AssertionError(f"The viewer closed before {prefix}")


def exercise(root, viewer, session, output):
    import caliper

    command = [viewer, "--session", session.session, "--stats", "--dump-dir", root]
    with subprocess.Popen(command, stderr=subprocess.PIPE, text=True) as process:
        try:
            receive(process.stderr, "ready ")
            require(session.attached(), "The viewer did not acquire the session")
            h, w = output.shape
            frames = []
            for seq, tensor in enumerate((output, output.flip(0)), start=1):
                require(caliper.show(tensor, "mnist", rate=0), "The producer refused the snapshot")
                receive(process.stderr, f"published mnist {seq}\n")
                info = json.loads((root / "mnist.json").read_text())
                require((info["seq"], info["imported"]) == (seq, 1), info)
                require((info["width"], info["height"]) == (w, h), info)
                pixels = (root / info["file"]).read_bytes()
                require(len(pixels) == h * w * 4, "Incomplete RGBA8 image")
                frames.append(tuple(pixels[i:i + w * 4] for i in range(0, len(pixels), w * 4)))
            require(frames[0] != frames[1] == frames[0][::-1], "Stale or partial MNIST frame")
        finally:
            process.terminate()
            tail = process.stderr.read()
            print(tail, end="")
            process.wait()
        require(process.returncode == 0, f"Viewer exit {process.returncode}")
        require(re.search(r"mnist:upd=\d+,seq=2,skipped=0,dropped=0,path=[^,]+,"
                          r"imported=1,copies=0,copy_bytes=0\b", tail), "Missing final zero-copy counters")
    require(not session.attached(), "The viewer left the session attached")
    require(session.segment("mnist").claims() == (-1, -1), "A slot claim survived shutdown")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("viewer", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        os.environ.update(CALIPER_DATA_DIR=directory, CALIPER_HIDDEN="1", CALIPER_TEST_NO_WINDOW="1")
        import torch
        import caliper
        from caliper._memory_pressure import ENV_PRESSURE_OVERRIDE, PressureLevel

        if not torch.accelerator.is_available():
            print("The session viewer needs a GPU")
            return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else 77
        # The ring can discard a publication under pressure. This case requires both.
        os.environ[ENV_PRESSURE_OVERRIDE] = PressureLevel.NORMAL.label
        output = trained_output(torch.accelerator.current_accelerator())
        session = open_producer(caliper)
        try:
            exercise(Path(directory), args.viewer.resolve(), session, output)
        finally:
            caliper.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
