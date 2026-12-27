"""Read agent tools from a private copy of the command declarations."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import commands


class CommandsReader(unittest.TestCase):
    def test_agent_tools_follow_declaration_order_on_each_read(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / commands.TABLE_JSON_REL
            source.parent.mkdir(parents=True)
            rows = [
                {"name": name, "effect": effect, "brief": f"Test {name}.", "agents": True}
                for name, effect in (("sample.show", "read"), ("detail.open", "change"), ("sample.more", "read"))
            ]
            source.write_text(json.dumps({"commands": rows}), encoding="utf-8")

            self.assertEqual(commands.read("tools detail sample", root).rows, [
                ("sample_show", "read", "Test sample.show."),
                ("detail_open", "change", "Test detail.open."),
                ("sample_more", "read", "Test sample.more."),
            ])
            rows[-1]["agents"] = False
            source.write_text(json.dumps({"commands": rows}), encoding="utf-8")
            self.assertEqual(commands.read("tools detail sample", root).rows, [
                ("sample_show", "read", "Test sample.show."),
                ("detail_open", "change", "Test detail.open."),
            ])

    def test_unknown_group_cannot_silently_shorten_a_table(self):
        with self.assertRaisesRegex(ValueError, "absent"):
            commands.read("tools state absent", Path(__file__).resolve().parents[3])
