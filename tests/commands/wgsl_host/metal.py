"""Run the defined cases of the CUDA suite on Metal with the same sources, inputs and expected words."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import host

# WGSL leaves the words of the first program open. Metal gets the words of the
# second program wrong. The comments of defined.wgsl give the reason for each.
NO_METAL = ("defined.not_a_number", "defined.wrong_on_metal")


def dispatches(cases):
    sources = dict(host.programs())
    for name, case in cases.items():
        program, _, entry = name.rpartition(".")
        before = [list(b"".join(map(host.pack, host.words(buffer)))) for buffer in case["before"]]
        yield name, {"source": sources[program], "entry": entry, "before": before, "groups": case["groups"]}


def main():
    cases = json.loads((host.TESTS / "expected.json").read_text())["cases"]
    for name in NO_METAL:
        del cases[name]
    # One process keeps the Metal queue for the set. Give each run its own
    # result file in the build folder, including when a previous run failed.
    with TemporaryDirectory(dir=Path.cwd()) as folder:
        status = subprocess.run([sys.argv[1]], cwd=folder, input=json.dumps(dict(dispatches(cases))),
                                text=True, check=False)
        if status.returncode:
            return status.returncode  # Preserve the GPU skip of gpu_skip.h.
        results = json.loads((Path(folder) / "metal.json").read_text())
    host.run_cases("Metal", lambda name, data, grid: [bytes(b) for b in results[name]], cases)
    return 0


if __name__ == "__main__":
    sys.exit(main())
