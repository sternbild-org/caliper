"""Check the source citations of the zero-copy animation against the checkout."""

import unittest

from docs.assets.animations import build


class SourceRefsTest(unittest.TestCase):
    def test_zero_copy_references_resolve_to_source_lines(self):
        compose = build._load_compose("zero-copy-handoff")
        refs = compose.resolve_refs()
        self.assertTrue(refs)
        for key, ref in refs.items():
            with self.subTest(reference=key):
                source = (compose.ROOT / ref["p"]).read_text(encoding="utf-8")
                self.assertEqual(source.splitlines()[ref["ln"] - 1].strip(), ref["code"])
