"""A reference in a command must preserve the fields on its reference page."""

import shutil
import tempfile
import unittest
from pathlib import Path

from tools.docs.readers import interpretation
from tools.registry import registry_commands

ROOT = Path(__file__).resolve().parents[3]


class CommandTableReferences(unittest.TestCase):
    def test_score_expansions_follow_a_reference_to_the_arguments(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(ROOT / "registry", root / "registry")
            source = root / registry_commands.SOURCE_REL
            text = source.read_text(encoding="utf-8")
            before, row = text.split('name = "run.eval"', 1)
            prefix, args = row.split("args = '''", 1)
            body, suffix = args.split("'''", 1)
            definition = f"score_args = '''{body}'''"
            prefix = before.replace("[defs]", f"[defs]\n{definition}") + 'name = "run.eval"' + prefix
            source.write_text(prefix + """args = '{"$ref":"#/$defs/score_args"}'""" + suffix, encoding="utf-8")
            self.assertEqual(interpretation.read("scores reply", root).rows,
                             interpretation.read("scores reply", ROOT).rows)
