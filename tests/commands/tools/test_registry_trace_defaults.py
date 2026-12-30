"""Registry ownership of trace defaults."""

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))

import registry  # noqa: E402


class TraceDefaultsRegistryTest(unittest.TestCase):
    def test_pruning_thresholds_owned_by_commands_registry(self):
        repo_root = HERE.parent
        limits_data = registry.load_registry(repo_root, "limits")
        registry.validate_limits(limits_data)
        entry = limits_data["limit"]["py_interp_pruning_thresholds"]
        self.assertEqual(entry["status"], "retired")
        self.assertEqual(entry["replaced_by"], "command_table_trace_defaults")
        self.assertEqual(entry["copies"], [])
        self.assertNotIn("derive", entry)
        self.assertNotIn("value", entry)

        limits_md = (repo_root / "docs/reference/limits.md").read_text(encoding="utf-8")
        active_part, _, retired_part = limits_md.partition("## Retired Limits")
        self.assertNotIn("`py_interp_pruning_thresholds`", active_part)
        self.assertIn(
            "| `py_interp_pruning_thresholds` | `tuning` | `command_table_trace_defaults` |",
            retired_part,
        )

        commands_data = registry.load_registry(repo_root, "commands")
        generated = (repo_root / "sdk/python/caliper/_trace_defaults_gen.py").read_text(encoding="utf-8")
        self.assertEqual(
            generated,
            registry.registry_command_bindings.render_trace_defaults(commands_data),
        )
        self.assertIn("TRACE_NODE_THRESHOLD = 0.8", generated)
        self.assertIn("TRACE_EDGE_THRESHOLD = 0.98", generated)
