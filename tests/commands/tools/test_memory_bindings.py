"""The system probes share the file and field names from machine_budget.h."""

import ast
import re
import unittest
from pathlib import Path

from tools.boundaries.native_source import strip_comments

ROOT = Path(__file__).resolve().parents[3]
PLATFORM = ROOT / "sdk/python/caliper/_platform"
HEADER = ROOT / "src/protocol/base/machine_budget.h"


class MemoryBindings(unittest.TestCase):
    def test_probe_inputs_match_machine_budget(self):
        header = strip_comments(HEADER.read_text(encoding="utf-8"))
        declarations = dict(re.findall(
            r'^inline constexpr (?:char|std::string_view|uint64_t) k(\w+)(?:\[\])? = ("[^"]*"|\d+);',
            header, re.MULTILINE))
        for platform, fields in (
            ("mac", ("MAC_RAM",)),
            ("linux", ("MEMBERSHIP", "UNIFIED", "GROUP_ROOT", "GROUP_LIMIT", "GROUP_USAGE",
                       "MEM_INFO", "AVAILABLE", "MEMORY_UNIT", "UNIT_BYTES")),
        ):
            module = ast.parse((PLATFORM / f"system_{platform}.py").read_text(encoding="utf-8"))
            values = {n.targets[0].id: n.value for n in module.body
                      if isinstance(n, ast.Assign) and isinstance(n.targets[0], ast.Name)}
            for field in fields:
                with self.subTest(field=field):
                    name = field.title().replace("_", "")
                    expected = ast.literal_eval(declarations[name])
                    self.assertEqual(ast.literal_eval(values[field]),
                                     expected.encode() if platform == "mac" else expected)
                    self.assertTrue(any(isinstance(n, ast.Name) and isinstance(n.ctx, ast.Load)
                                        and n.id == field for n in ast.walk(module)))

    def test_mac_consumers_share_the_ram_key(self):
        for path in ("src/protocol/platform/memory_mac.cpp", "src/core/platform/feed_provider_mac.mm"):
            source = strip_comments((ROOT / path).read_text(encoding="utf-8"))
            self.assertIn("kMacRam", source)
            self.assertNotIn('"hw.memsize"', source)
