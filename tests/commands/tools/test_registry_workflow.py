"""Docs workflow coverage of registry outputs."""

import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))

import registry  # noqa: E402


class DocsWorkflowTest(unittest.TestCase):
    def test_a_change_of_each_registry_output_starts_the_drift_check(self):
        workflow = (HERE.parent / ".github/workflows/docs.yml").read_text(encoding="utf-8")
        self.assertIn("- run: python tools/registry/registry.py --check\n", workflow)
        paths = re.search(r"^      filter: >-\n((?: {8}\S.*\n)+)", workflow, re.MULTILINE)[1].split()
        # In a path filter of GitHub Actions, * stops at a slash and ** does not.
        filters = [re.compile(re.escape(p).replace(r"\*\*", ".*").replace(r"\*", "[^/]*")) for p in paths]
        outputs = {target.rel for handler in registry.HANDLERS.values()
                   for target in (*handler.full_targets, *handler.block_targets)}
        generators = {f"tools/registry/{path.name}" for path in (HERE / "registry").glob("registry*.py")}
        self.assertEqual([p for p in sorted(outputs | generators) if not any(f.fullmatch(p) for f in filters)], [])
