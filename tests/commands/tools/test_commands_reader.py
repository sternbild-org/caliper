"""Read agent tools from a private copy of the command declarations."""

import shutil
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import commands


class CommandsReader(unittest.TestCase):
    def test_agent_tools_follow_declaration_order_on_each_read(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            shutil.copytree(Path(__file__).resolve().parents[3] / "registry", root / "registry")
            source = root / "registry/commands.toml"
            with source.open("a", encoding="utf-8") as file:
                for group in ("sample", "detail"):
                    file.write(f'\n[groups.{group}]\ntitle = "{group}"\nsummary = "Test group."\n')
                for name, effect in (("sample.show", "read"), ("detail.open", "change"), ("sample.more", "read")):
                    file.write(f"""
[[commands]]
name = "{name}"
effect = "{effect}"
brief = "Test {name}."
summary = "Test the command."
mutates = false
destructive = false
frame_thread = false
result = '{{"type":"number"}}'
examples = ["{{}}"]
""")

            self.assertEqual(commands.read("tools detail sample", root).rows, [
                ("sample_show", "read", "Test sample.show."),
                ("detail_open", "change", "Test detail.open."),
                ("sample_more", "read", "Test sample.more."),
            ])
            with source.open("a", encoding="utf-8") as file:
                file.write("agents = false\n")
            self.assertEqual(commands.read("tools detail sample", root).rows, [
                ("sample_show", "read", "Test sample.show."),
                ("detail_open", "change", "Test detail.open."),
            ])

    def test_unknown_group_cannot_silently_shorten_a_table(self):
        with self.assertRaisesRegex(ValueError, "absent"):
            commands.read("tools state absent", Path(__file__).resolve().parents[3])
