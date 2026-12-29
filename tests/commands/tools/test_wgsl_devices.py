"""The comparisons of the kernel tests (tests/commands/wgsl_host/), without a GPU."""

import json
import sys
import unittest
from pathlib import Path
from struct import pack, unpack

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "wgsl_host"))
import devices
import expected_f32
import host

LAYOUT = [True, False]  # an item of one f32 and one integer


def same(a, b, any_order=False):
    return devices.difference(b"".join(a), b"".join(b), LAYOUT, any_order) is None


class Comparison(unittest.TestCase):
    def test_an_integer_needs_equal_bytes(self):
        # As f32, both pairs are inside the permitted error.
        for a, b in ((3, 500), (0x817F40C1, 0x817F40C0)):
            for any_order in (False, True):
                self.assertTrue(same([pack("<fI", 1, a)], [pack("<fI", 1, a)], any_order))
                self.assertFalse(same([pack("<fI", 1, a)], [pack("<fI", 1, b)], any_order))

    def test_an_f32_has_the_permitted_error(self):
        word = 0x49742400  # 1000000, where a step is larger than the absolute error
        for a, b, equal in ((word, word + 5, True), (word, word + 6, False), (3, 500, True), (0, 1 << 31, True),
                            (0x7FC00000, 0xFFC00001, True), (0x7FC00000, word, False)):
            self.assertEqual(same([pack("<2I", a, 7)], [pack("<2I", b, 7)]), equal, (a, b))

    def test_the_items_of_an_atomic_counter_are_a_set(self):
        a, b = pack("<fI", 1, 3), pack("<fI", 1, 500)
        self.assertTrue(same([a, b], [b, a], any_order=True))
        self.assertFalse(same([a, b], [b, a]))
        self.assertFalse(same([a, b], [b, b], any_order=True))

    def test_only_an_f32_below_the_normal_range_becomes_a_number(self):
        value = b"".join(devices.normal_inputs(LAYOUT, pack("<4I", 8, 8, 0x3F800000, 0)))
        self.assertEqual(value, pack("<fIfI", 8, 8, 1, 0))


class DefinedResults(unittest.TestCase):
    def test_a_result_has_the_bound_of_its_operation(self):
        cases = json.loads(expected_f32.EXPECTED.read_text())["cases"]
        for name in ("defined.functions", "defined.vectors", "defined.layouts", "row_norms.measure"):
            for buffer, after in cases[name]["after"].items():
                for i, want in enumerate(after):
                    if isinstance(want, int):
                        continue
                    low, *_, high = want if isinstance(want, list) else [want, want]
                    # Away from zero, a larger word is a larger distance.
                    first, last = sorted(unpack("<I", pack("<f", end))[0] for end in (low, high))
                    with self.subTest(name=name, buffer=buffer, word=i):
                        self.assertTrue(host.agrees(want, pack("<I", first)))
                        self.assertTrue(host.agrees(want, pack("<I", last)))
                        self.assertFalse(host.agrees(want, pack("<I", last + 1)))
                        if first:
                            self.assertFalse(host.agrees(want, pack("<I", first - 1)))

    def test_the_ranges_follow_the_rules_of_wgsl(self):
        text = expected_f32.EXPECTED.read_text()
        self.assertEqual(expected_f32.write(text), text)


if __name__ == "__main__":
    unittest.main()
