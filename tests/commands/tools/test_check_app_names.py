"""The baseline of the instrument name check in a small source tree."""

import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools" / "boundaries"))

import check_app_names_no_instrument as names

HOST = "src/runtime/guides.cpp"
BASELINE = names.Counter({(HOST, "First Dial"): 1})


class Baseline(unittest.TestCase):
    def check(self, *titles):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            for number, name in enumerate(("First Dial", "Second Dial")):
                manifest = root / f"examples/{number}.caliper.toml"
                manifest.parent.mkdir(exist_ok=True)
                manifest.write_text(f'[instrument]\nid = "test.dial{number}"\nname = "{name}"\n')
            host = root / HOST
            host.parent.mkdir(parents=True)
            host.write_text("".join(f'    {{"dial", {{"{title}", "Question"}}}},\n' for title in titles))
            hits, stale = names.compare(names.find_hits(root, names.collect_needles(root)), BASELINE)
            return [(number, title) for _, number, title, _ in hits], stale

    def test_listed_title_passes(self):
        self.assertEqual(self.check("First Dial"), ([], []))

    def test_new_title_in_a_listed_file_fails(self):
        self.assertEqual(self.check("First Dial", "Second Dial"), ([(2, "Second Dial")], []))

    def test_second_copy_of_a_listed_title_fails(self):
        self.assertEqual(self.check("First Dial", "First Dial"), ([(2, "First Dial")], []))

    def test_stale_entry_fails(self):
        self.assertEqual(self.check(), ([], [(HOST, "First Dial")]))


if __name__ == "__main__":
    unittest.main()
