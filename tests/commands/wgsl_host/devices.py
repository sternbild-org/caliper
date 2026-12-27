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
import random
import struct
import subprocess
import sys
from pathlib import Path

import host

# The compiler of the NVIDIA driver ends the process on the first program. The
# SPIR-V writer of Naga refuses an atomic function on an array element. The third
# program has 128 threads on one axis, and Vulkan on this GPU permits 64 there. WGSL
# leaves the words of the last program open.
NO_VULKAN = ("surface-derive.", "bounds.atomic_", "defined.groups", "defined.not_a_number")


class Devices:
    def __init__(self, program, sources):
        self.process = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.sources = sources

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


# The buffers of a program that hold the bits of an f32 in words of the type u32.
F32_BITS = {
    "defined.functions": [0],
    "defined.vectors": [0],
    "depth-derive.copy_depth": [2, 3],
    "depth-derive-depth-u16.copy_depth": [3],
}


def float_words(spirv):
    """The places of the f32 words in an item of each buffer, in (group, binding) order, from the types
    of a SPIR-V module. The numbers are the opcodes and the decorations of the SPIR-V specification."""
    code = struct.unpack(f"<{len(spirv) // 4}I", spirv)
    types, constants, variables, decorations = {}, {}, {}, {}
    at = 5  # after the header, one instruction at a time
    while at < len(code):
        opcode, end = code[at] & 0xFFFF, at + (code[at] >> 16)
        match opcode, code[at + 1 : end]:
            case 71, (target, decoration, value):
                decorations[target, decoration] = value
            case 72, (target, member, decoration, value):
                decorations[target, member, decoration] = value
            case 43, (_, constant, value):
                constants[constant] = value
            case 59, (pointer, variable, *_):
                variables[variable] = pointer
            case (21 | 22 | 23 | 24 | 28 | 29 | 30 | 32), (kind, *parts):
                types[kind] = opcode, parts
        at = end

    def places(kind):
        opcode, parts = types[kind]
        if opcode == 21:    # OpTypeInt
            return []
        if opcode == 22:    # OpTypeFloat
            return [0]
        if opcode == 30:    # OpTypeStruct, with the decoration Offset
            children = [(part, decorations[kind, i, 35] // 4) for i, part in enumerate(parts)]
        elif opcode == 29:  # OpTypeRuntimeArray, of which an item holds one element
            children = [(parts[0], 0)]
        elif opcode == 28:  # OpTypeArray, with the decoration ArrayStride
            children = [(parts[0], i * decorations[kind, 6] // 4) for i in range(constants[parts[1]])]
        else:               # OpTypeVector, or OpTypeMatrix, whose column of two words has no gap behind it
            stride = 1 if opcode == 23 else 2 if types[parts[0]][1][1] == 2 else 4
            children = [(parts[0], i * stride) for i in range(parts[1])]
        return [start + place for child, start in children for place in places(child)]

    buffers = [variable for variable in variables if (variable, 33) in decorations]  # Binding, and DescriptorSet is 34
    buffers.sort(key=lambda variable: (decorations[variable, 34], decorations[variable, 33]))
    return [places(types[variables[variable]][1][1]) for variable in buffers]


def layouts(name, bindings):
    """For each buffer, whether each word of an item is an f32. A program without SPIR-V has only atomic
    words, which are integers."""
    spirv = Path(name + ".spv")
    floats = float_words(spirv.read_bytes()) if spirv.exists() else [[]] * len(bindings)
    for i, (binding, places) in enumerate(zip(bindings, floats, strict=True)):
        yield [word in places or i in F32_BITS.get(name, []) for word in range(int(binding[1:]) // 4)]


def normal_inputs(layout, value):
    """The input without an f32 below the normal range: such a word holds its bits as a number. WGSL permits
    zero for such a value, thus a program that tests it has two correct results."""
    for i, (word,) in enumerate(struct.iter_unpack("<I", value)):
        small = layout[i % len(layout)] and 0 < word < 1 << 23
        yield struct.pack("<f" if small else "<I", word)


def close(a, b, is_float):
    """Whether two words are one result of WGSL: equal, or two f32 inside the permitted error."""
    if a == b:
        return True
    if not is_float:
        return False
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


def difference(a, b, layout, any_order):
    """The first pair of items that differ, or None. In any order, the items of both sides are a
    set, because atomicAdd gives their places in any order."""
    left, right = items(a, 4 * len(layout)), items(b, 4 * len(layout))
    pairs = [(x, y) for x, y in zip(left, right, strict=True) if not all(map(close, x, y, layout))]
    if not pairs or not any_order:
        return pairs[0] if pairs else None
    rest = [y for _, y in pairs]
    for x, y in pairs:
        match = next((other for other in rest if all(map(close, x, other, layout))), None)
        if match is None:
            return x, y
        rest.remove(match)
    return None


def show(item, layout):
    return " ".join(word[::-1].hex() + (f" ({struct.unpack('<f', word)[0]:g})" if is_float else "")
                    for word, is_float in zip(item, layout, strict=True))


def generated_programs():
    # Use the issue number as the replay seed. One program per ordered pair
    # covers both orders of the arithmetic and bitwise operations, and repeats.
    seed = 523
    operators = ("+", "-", "*", "&", "|", "^")
    print(f"WGSL seed {seed}, {len(operators) ** 2} generated programs", flush=True)
    rng = random.Random(seed)
    for left in operators:
        for right in operators:
            # Each literal can use all 32 bits of a WGSL u32.
            literal = rng.getrandbits(32)
            a, b = rng.sample(("x", "~x", "reverseBits(x)", "countOneBits(x)"), 2)
            yield f"""@group(0) @binding(0) var<storage, read_write> words: array<u32>;
@compute @workgroup_size(1)
fn run(@builtin(global_invocation_id) id: vec3u) {{
    let x = words[id.x];
    let y = {a} {left} {literal}u;
    words[id.x] = y {right} {b};
}}"""


def compare_generated(devices, entry, index):
    # Exercise zero, one, the sign bit transition and the last u32.
    # WGSL, Integer Types and Arithmetic Expressions: integer results are
    # exact modulo 2^32. Compare every bit, including on overflow.
    words = (0, 1, 0x7fffffff, 0x80000000, 0xffffffff)
    data = [struct.pack(f"<{len(words)}I", *words)]
    grid = [len(words), 1, 1]  # One invocation per word, with no shared writes.
    name, threads, *_ = entry
    reference = host.execute("checked", index, threads, data, grid)
    cuda, vulkan = devices.run(name, data, grid)
    if cuda != reference or vulkan != reference:
        raise ValueError(f"{name}: processor {reference}, CUDA {cuda}, Vulkan {vulkan}")


def main():
    library, program = (Path(arg).resolve() for arg in sys.argv[1:3])
    output = Path(sys.argv[3])
    output.mkdir(parents=True, exist_ok=True)
    os.chdir(output)
    sources = dict(host.programs())
    generated = {f"generated-{i}": text for i, text in enumerate(generated_programs())}
    sources.update(generated)
    entries = list(host.translate(library, sources.items()))
    alone = [entry for entry in entries if entry[0].startswith(NO_VULKAN)]
    written = [entry for entry in entries if entry[0].rpartition(".")[0] in generated]
    host.compile_host(alone + written)
    devices = Devices(program, sources)
    for index, entry in enumerate(written, start=len(alone)):
        compare_generated(devices, entry, index)
    cases = json.loads((host.TESTS / "expected.json").read_text())["cases"]
    host.run_cases("CUDA", lambda *run: devices.run(*run)[0], cases)
    cases = {name: case for name, case in cases.items() if not name.startswith(NO_VULKAN)}
    host.run_cases("Vulkan", lambda *run: devices.run(*run)[1], cases)
    failures = []
    compared = equal = 0
    for entry in entries:
        name, threads, flat, bindings, _ = entry
        if name.rpartition(".")[0] in generated:
            continue
        grid = [2, 2, 1] if flat else [3, 1, 1]
        words = list(layouts(name, bindings))
        for variant in host.SETS:
            data = [b"".join(normal_inputs(*pair)) for pair in zip(words, host.inputs(name, bindings, variant), strict=True)]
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
            for i, (layout, x, y) in enumerate(zip(words, cuda, reference, strict=True)):
                pair = difference(x, y, layout, atomic)
                if pair:
                    failures.append(f"{name} ({variant}): buffer {i} has {show(pair[0], layout)} on CUDA "
                                    f"and {show(pair[1], layout)} on {place}")
    print(f"{len(entries) - len(written)} fixed programs, {compared} runs on both backends, {equal} with equal bytes, "
          f"{len(alone)} fixed and {len(written)} generated programs compared with their host form")
    devices.process.stdin.close()
    if status := devices.process.wait():
        failures.append(f"The program ended with status {status}")
    if failures:
        raise SystemExit("\n".join(failures))


if __name__ == "__main__":
    main()
