"""Compare the CUDA kernels of the program set with Vulkan on the same GPU.

    devices.py LIBRARY PROGRAM FOLDER

LIBRARY is the static library caliper_wgsl, PROGRAM is the build of devices.cpp,
and FOLDER receives all output. The programs, the inputs and the defined results
are those of host.py. The rule of the comparison follows the accuracy that the
WGSL specification permits. A program with no Vulkan result is compared with its
host form, which is the same text on the processor.
"""

import json
import os
import struct
import subprocess
import sys
from pathlib import Path

import host

# The compiler of the NVIDIA driver ends the process on the first program. The
# SPIR-V writer of Naga refuses an atomic function on an array element. The third
# program has 128 threads on one axis, and Vulkan on this GPU permits 64 there.
NO_VULKAN = ("surface-derive.", "bounds.atomic_", "defined.groups")


class Devices:
    def __init__(self, program):
        self.process = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.sources = dict(host.programs())

    def run(self, name, data, grid):
        program, _, entry = name.rpartition(".")
        Path("source.wgsl").write_text(self.sources[program])
        files = [Path(f"binding{i}") for i in range(len(data))]
        for file, value in zip(files, data, strict=True):
            file.write_bytes(value)
        compared = not name.startswith(NO_VULKAN)
        print("source.wgsl", entry, *grid, int(compared), *files, file=self.process.stdin, flush=True)
        if self.process.stdout.readline() != "done\n":
            raise RuntimeError(f"{name} ended the program with status {self.process.wait()}")
        cuda = [Path(f"{file}.cuda").read_bytes() for file in files]
        return cuda, [Path(f"{file}.vulkan").read_bytes() for file in files] if compared else None


def depth_inputs(bindings, data):
    """The inputs of the depth piece without a value below the normal range of f32. WGSL permits zero
    for such a value, and the piece tests its values against zero. Thus both branches are correct."""
    for binding, value in zip(bindings, data, strict=True):
        if binding[0] != "u":
            small = [abs(x) < 2**-126 for (x,) in struct.iter_unpack("<f", value)]
            value = b"".join(bytes(4) if zero else value[4 * i : 4 * i + 4] for i, zero in enumerate(small))
        elif binding == "u56":       # the uniform `params`, whose second member is the scale of each depth
            value = value[:4] + struct.pack("<f", 0.5) + value[8:]
        yield value


def close(a, b):
    """Whether two words are one result of WGSL: equal, or two f32 inside the permitted error."""
    if a == b:
        return True
    x, y = (struct.unpack("<f", word)[0] for word in (a, b))
    if x != x or y != y:
        return x != x and y != y       # the sign and the payload of a NaN are free
    # WGSL permits zero for a value below the normal range.
    x, y = (0.0 if abs(value) < 2**-126 else value for value in (x, y))
    if abs(x - y) <= 2**-11:           # the permitted error of sin and cos
        return True
    # A division may differ by 2.5 units in the last place on each side.
    steps = [i if i < 1 << 31 else (1 << 31) - i for i in (struct.unpack("<I", word)[0] for word in (a, b))]
    return abs(steps[0] - steps[1]) <= 5


def items(data, size):
    return [[item[i : i + 4] for i in range(0, size, 4)] for (item,) in struct.iter_unpack(f"{size}s", data)]


def difference(a, b, size, any_order):
    """The first pair of items that differ, or None. In any order, the items of both sides are a
    set, because atomicAdd gives their places in any order."""
    left, right = items(a, size), items(b, size)
    pairs = [(x, y) for x, y in zip(left, right, strict=True) if not all(map(close, x, y))]
    if not pairs or not any_order:
        return pairs[0] if pairs else None
    rest = [y for _, y in pairs]
    for x, y in pairs:
        match = next((other for other in rest if all(map(close, x, other))), None)
        if match is None:
            return x, y
        rest.remove(match)
    return None


def show(item):
    return " ".join(f"{word[::-1].hex()} ({struct.unpack('<f', word)[0]:g})" for word in item)


def main():
    library, program = (Path(arg).resolve() for arg in sys.argv[1:3])
    output = Path(sys.argv[3])
    output.mkdir(parents=True, exist_ok=True)
    os.chdir(output)
    entries = list(host.translate(library))
    alone = [entry for entry in entries if entry[0].startswith(NO_VULKAN)]
    host.compile_host(alone)
    devices = Devices(program)
    expected = json.loads((host.TESTS / "expected.json").read_text())
    host.run_cases(lambda *run: devices.run(*run)[0], expected["cases"])
    failures = []
    compared = equal = 0
    for entry in entries:
        name, threads, flat, bindings, _ = entry
        grid = [2, 2, 1] if flat else [3, 1, 1]
        for variant in host.SETS:
            data = list(host.inputs(name, bindings, variant))
            if name.startswith("depth-derive"):
                data = list(depth_inputs(bindings, data))
            cuda, vulkan = devices.run(name, data, grid)
            for i, (binding, before, after) in enumerate(zip(bindings, data, cuda, strict=True)):
                if binding[0] != "w" and before != after:
                    failures.append(f"{name} ({variant}): CUDA changed the input {i}")
            reference, place = vulkan, "Vulkan"
            if vulkan is None:
                reference, place = host.execute("checked", alone.index(entry), threads, data, grid), "the processor"
            compared += vulkan is not None
            equal += cuda == vulkan
            atomic = "atomicAdd" in devices.sources[name.rpartition(".")[0]]
            for i, (binding, x, y) in enumerate(zip(bindings, cuda, reference, strict=True)):
                size = int(binding[1:])
                pair = difference(x, y, 4 if len(x) % size else size, atomic)
                if pair:
                    failures.append(f"{name} ({variant}): buffer {i} has {show(pair[0])} on CUDA and {show(pair[1])} on {place}")
    print(f"{len(entries)} programs, {compared} runs on both backends, {equal} with equal bytes, "
          f"{len(alone)} programs compared with their host form")
    devices.process.stdin.close()
    if status := devices.process.wait():
        failures.append(f"The program ended with status {status}")
    if failures:
        raise SystemExit("\n".join(failures))


if __name__ == "__main__":
    main()
