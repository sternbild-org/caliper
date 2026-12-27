"""Check the intervention duration that clients read in the command table."""

import json
import unittest
from pathlib import Path

from tools.registry import registry, registry_commands


class InterventionLimitTest(unittest.TestCase):
    def test_intervene_set_tracks_the_registered_duration(self):
        root = Path(__file__).resolve().parents[3]
        data = registry.load_registry(root, "commands")
        limits = registry.load_registry(root, "limits")
        # A different duration distinguishes a registry reference from a literal.
        linger = limits["limit"]["py_programs_linger_s"]
        linger["value"] *= 2
        data["_limits"] = limits
        table = json.loads(registry_commands.render_table_json(data))
        command = next(row for row in table["commands"] if row["name"] == "intervene.set")
        self.assertIn(f"{linger['value']:g} seconds", command["summary"])
