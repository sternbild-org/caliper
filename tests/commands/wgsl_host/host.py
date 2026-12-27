"""Run the CUDA kernels of the program set on the processor, under the sanitizers.

    host.py LIBRARY FOLDER

LIBRARY is the static library caliper_wgsl, and FOLDER receives all output. The
test translates each program of programs.toml, reads its text for a token that
opens memory, and runs it with three sets of inputs. The control is the same
text without the bounds check. A sanitizer must report each program that
expected.json lists as a control. expected.json also holds the words of each
case with a defined result.
"""

import json
import math
import os
import random
import re
import struct
import subprocess
import sys
import tomllib
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[2]
CRATE = ROOT / "tools/shaders/caliper-wgsl"
CXX = os.environ.get("CXX", "c++")
PRELUDE = (CRATE / "src/cuda_prelude.h").read_text()
SETS = ("zero", "mixed", "tiny")
# An access outside a buffer, and one outside an array of a function. GCC and
# Clang name the second one differently.
REPORT = re.compile(
    "ERROR: AddressSanitizer:|runtime error: .*(index .* out of bounds|insufficient space for an object)"
)


def programs():
    for name, case in tomllib.loads((TESTS / "programs.toml").read_text()).items():
        if "blueprint" in case:
            blueprint = tomllib.loads((ROOT / case["blueprint"]).read_text())
            yield name, next(p["wgsl"] for p in blueprint["program"] if p["id"] == case["id"])
        else:
            parts = [case.get("wgsl", "")]
            parts.extend((ROOT / f).read_text() for f in case.get("files", []))
            yield name, "\n".join(parts)


# Only the writer's value types, statements, binding operations and generated
# names may follow the fixed prelude. In particular, no *, &, [], ->, cast,
# raw field, CUDA intrinsic or preprocessor token can reach the compiler.
WORDS = set("""
    FN KERNEL SHARED Ref Location Input Output Place Mem Context Rounds V M A
    i32 u32 f32 bool void struct static const auto true false if else switch case
    default break continue do while return first rounds next entry caliper_main
    b c p v index global local group groups size local_index local_id block_id
    grid_size sync_group location member field item length get put at atomic
    compare atomic_op compare_exchange Op Add Sub Min Max And Or Xor Load Exchange
    vector splat bits to_bool to_i32 to_u32 to_f32 sel neg lnot bnot add sub mul
    div mod eq ne lt le gt ge band bxor bor shl shr
""".split())
WORDS.update(re.findall(r"\bm_\w+\b", PRELUDE))


def check_tokens(name, body):
    for token in re.findall(r"\w+|[^\s,.{};:()<>!=]", body):
        if token not in WORDS and not re.fullmatch(r"[Sabefglm]\d+|(?:0x[\da-f]+|\d+)u?", token):
            raise ValueError(f"{name} uses a token outside the value interface: {token!r}")
    if re.search(r"\.\s*c\b", body):
        raise ValueError(f"{name} accesses raw local storage")


def translate(library, sources=None):
    subprocess.run([CXX, "-std=c++17", "-I", CRATE / "include", TESTS / "translate.cpp",
                    library, "-ldl", "-pthread", "-o", "translate"], check=True)
    for name, source in programs() if sources is None else sources:
        output = subprocess.check_output(["./translate", name], input=source, text=True)
        if not output.strip():
            raise ValueError(f"{name} has no compute entry")
        for line in output.splitlines():
            entry, x, y, z, *bindings = line.split()
            text = Path(entry + ".cu").read_text()
            if not text.startswith(PRELUDE):
                raise ValueError(f"{entry} lacks the prelude")
            body = text[len(PRELUDE):]
            check_tokens(entry, body)
            yield entry, math.prod(map(int, (x, y, z))), int(y) > 1, bindings, body


def compile_host(entries):
    # Each generated body ends its own namespace. Share one prelude across
    # all entries to avoid recompilation of the sanitizer and thread support.
    with Path("entries.h").open("w") as header:
        for i, (name, *_, body) in enumerate(entries):
            print(f'namespace p{i} {{\n#line 1 "{name}"\n{body}', file=header)
        print("void run(int entry, const std::vector<Binding>& views) { switch (entry) {", file=header)
        for i in range(len(entries)):
            print(f"case {i}: return launch(p{i}::caliper_main, views);", file=header)
        print("default: std::abort(); } }", file=header)

    # The control removes the common predicate, including the final word
    # check. The CUDA library itself has no option to disable it.
    check = "return i < count;"
    if PRELUDE.count(check) != 1:
        raise ValueError("Cannot build the control without the check")
    for exe, text in [("checked", PRELUDE), ("control", PRELUDE.replace(check, "return true;"))]:
        Path("prelude.h").write_text(text)
        # C++20 supplies the host barrier. Disable contraction as in NVRTC.
        subprocess.run([CXX, "-std=c++20", "-O1", "-pthread", "-ffp-contract=off",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-fno-omit-frame-pointer", "-I.", TESTS / "host.cpp", "-o", exe], check=True)


def storage_word(rng):
    # A small index, an index out of range or an ordinary float.
    kind = rng.random()
    if kind < 0.25:
        return struct.pack("<I", rng.randrange(64))
    if kind < 0.28:
        return struct.pack("<I", rng.choice([1 << 12, 1 << 20, (1 << 30) + 1, 1 << 31, (1 << 32) - 1]))
    return struct.pack("<f", rng.gauss(0, 1))


def inputs(name, bindings, variant):
    # The seed is the name, thus each run gives the same words. A uniform word
    # holds a small count, because a large one makes a loop of many hours.
    rng = random.Random(f"{name} {variant}")
    for binding in bindings:
        kind, words = binding[0], int(binding[1:]) // 4
        if kind == "u":
            yield struct.pack(f"<{words}I", *rng.choices([0, 1, 2, 3, 5, 8, 16, 33, 64], k=words))
            continue
        words *= rng.randint(1, 3 if variant == "tiny" else 700)
        if kind == "w" and variant == "zero":
            yield bytes(4 * words)
        else:
            yield b"".join(storage_word(rng) for _ in range(words))


def execute(exe, i, threads, data, grid):
    files = [Path(f"binding{j}") for j in range(len(data))]
    for file, value in zip(files, data, strict=True):
        file.write_bytes(value)
    args = [f"./{exe}", str(i), str(threads), *map(str, grid), *files]
    result = subprocess.run(args, check=False, stderr=subprocess.PIPE, text=True)
    if result.returncode:
        if exe == "control" and REPORT.search(result.stderr):
            return None
        raise RuntimeError(f"{args} returned {result.returncode}\n{result.stderr}")
    if result.stderr:
        raise RuntimeError(result.stderr)
    return [p.read_bytes() for p in files]


def run_set(entries, controls):
    reported = set()
    changed = 0
    for i, (name, threads, flat, bindings, _) in enumerate(entries):
        grid = [2, 2, 1] if flat else [3, 1, 1]
        for variant in SETS:
            try:
                data = list(inputs(name, bindings, variant))
                result = execute("checked", i, threads, data, grid)
                for binding, before, after in zip(bindings, data, result, strict=True):
                    if binding[0] != "w" and before != after:
                        raise ValueError("An input changed")
                changed += result != data
                if execute("control", i, threads, data, grid) is None:
                    reported.add(name)
            except Exception as error:
                raise RuntimeError(f"{name} ({variant})") from error
    print(f"{len(entries)} programs, {len(entries) * len(SETS)} runs without a report, {changed} with a changed output, "
          f"{len(reported)} programs with a report in the control")
    Path("reports.json").write_text(json.dumps(sorted(reported), indent=2))
    if missing := sorted(set(controls) - reported):
        raise ValueError(f"The control gives no report for {missing}")


# In expected.json, a buffer is a list of words, or the count of its zero words. A number with a
# decimal point is an f32, and each other number is an integer modulo 2^32.
def words(buffer):
    return [0] * buffer if isinstance(buffer, int) else buffer


def pack(word):
    return struct.pack("<f", word) if isinstance(word, float) else struct.pack("<I", word % (1 << 32))


def agrees(want, got):
    # WGSL permits an error of 2^-11 for sin and cos, and tan is their
    # quotient. No other function of the set may have a larger error.
    if isinstance(want, float):
        return abs(struct.unpack("<f", got)[0] - want) <= 2**-10 * max(1, abs(want))
    return pack(want) == got


def run_cases(place, run, cases):
    wrong = []
    for name, case in cases.items():
        before = [words(buffer) for buffer in case["before"]]
        result = run(name, [b"".join(map(pack, b)) for b in before], case["groups"])
        for j, after in enumerate(result):
            want = case["after"].get(str(j), before[j])
            for k, (x, y) in enumerate(zip(want, struct.iter_unpack("4s", after), strict=True)):
                if not agrees(x, y[0]):
                    wrong.append(f"{name}: word {k} of buffer {j} is {y[0][::-1].hex()} on {place} and not {x}")
    if wrong:
        raise ValueError("\n".join(wrong))
    print(f"{len(cases)} cases with the defined results on {place}")


if __name__ == "__main__":
    library = Path(sys.argv[1]).resolve()
    output = Path(sys.argv[2])
    output.mkdir(parents=True, exist_ok=True)
    os.chdir(output)
    expected = json.loads((TESTS / "expected.json").read_text())
    entries = list(translate(library))
    print(f"Read the text of {len(entries)} programs", flush=True)
    compile_host(entries)
    index = {name: (i, threads) for i, (name, threads, *_) in enumerate(entries)}
    run_cases("the processor", lambda name, data, grid: execute("checked", *index[name], data, grid), expected["cases"])
    run_set(entries, expected["controls"])
