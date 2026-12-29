"""Limits registry validation, generation, and drift checks."""

import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))
if str(HERE.parent / "tests/support") not in sys.path:
    sys.path.insert(0, str(HERE.parent / "tests/support"))

from registry_fixtures import RegistryCommandMixin  # noqa: E402

import registry  # noqa: E402

SAMPLE_LIMITS_TOML = """\
schema_version = 1

[limit.history_budget]
summary = "Memory that step history may hold."
source = "Share of physical RAM; floor is the previous fixed 768 MiB."
status = "active"
class = "memory_budget"
floor = "768 MiB"
derive = { rule = "ram_share", share = 0.02 }
env = "CALIPER_HISTORY_BUDGET"
copies = [
    { file = "src/protocol/base/machine_budget.h", pattern = '(?:kHistoryBudgetRule|kHistoryRamShare)' },
]

[limit.gpu_working_set_budget]
summary = "GPU staging pool derived from device working-set memory."
source = "Scales with Metal working set or CUDA VRAM."
status = "active"
class = "memory_budget"
derive = { rule = "gpu_working_set", share = 0.5 }
env = ["CALIPER_GPU_MEMORY_BYTES", "CALIPER_MACHINE_RAM_BYTES"]
copies = [
    { file = "src/protocol/base/machine_budget.h", pattern = 'metal_working_set_bytes' },
]

[limit.query_row_paging]
summary = "Workspace queries stream pages through cursors."
source = "Cursor paging replaces the former 100k query row ceiling."
status = "active"
class = "result_cap"
derive = { rule = "cursor_paging" }
copies = [
    { file = "src/core/loaders/db.cpp", pattern = 'next_cursor' },
]

[limit.scene_batch_stream]
summary = "Large scene updates split into streamed parts."
source = "Wire protocol 3.2 resource streaming."
status = "active"
class = "result_cap"
derive = { rule = "stream_parts", cap = "512 MiB", base = "64 MiB" }
copies = [
    { file = "sdk/python/caliper/_wire_scenes.py", pattern = 'split_update' },
]

[limit.peer_silence_watchdog]
summary = "Silence window before Caliper closes an unresponsive peer."
source = "Bounds silent TCP stalls without capping active work."
status = "active"
class = "wait"
value = "30 s"
env = "CALIPER_SILENCE_TIMEOUT"
copies = [
    { file = "src/host/net/watchdog.h", pattern = 'kSilenceTimeout = "(?P<value>[^"]+)"' },
]

[limit.reconnect_backoff]
summary = "Delay between viewer reconnect attempts."
source = "Exponential backoff avoids reconnect storms."
status = "active"
class = "wait"
derive = { rule = "exponential_backoff", cap = "5 s", base = "250 ms" }
copies = [
    { file = "src/host/net/watchdog.h", pattern = 'kReconnectBackoff' },
]

[limit.max_ws_frame_bytes]
summary = "Single WebSocket frame size ceiling for untrusted input."
source = "Prevents a malformed header from allocating unbounded memory."
status = "active"
class = "input_safety"
value = 67108864
copies = [
    { file = "src/host/net/frame_bounds.h", pattern = 'kMaxWsFrameBytes = (\\d+);' },
]

[limit.shader_cache_buckets]
summary = "Hash bucket count for compiled pipeline lookups."
source = "Measured against standard shader suites."
status = "active"
class = "tuning"
value = 256
copies = [
    { file = "src/host/renderer/cache.h", pattern = 'kShaderCacheBuckets = (?P<value>\\d+);' },
]

[limit.legacy_query_row_cap]
summary = "Former fixed 100k row limit on workspace queries."
source = "Replaced by cursor paging in PR 3."
status = "retired"
replaced_by = "query_row_paging"
class = "result_cap"
copies = []
"""


class LimitsRegistryTest(RegistryCommandMixin, unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self._stage_limits_repo(self.root)

    def tearDown(self):
        self.tmp.cleanup()

    def _stage_limits_repo(self, root: Path, limits_toml: str = SAMPLE_LIMITS_TOML) -> None:
        self._write(root, "registry/limits.toml", limits_toml)
        self._write(
            root,
            "src/protocol/base/machine_budget.h",
            "inline constexpr double kHistoryBudgetRule = 0.02;\n"
            "uint64_t metal_working_set_bytes = 0;\n",
        )
        self._write(root, "src/core/loaders/db.cpp", "std::string next_cursor;\n")
        self._write(root, "sdk/python/caliper/_wire_scenes.py", "def split_update():\n    pass\n")
        self._write(
            root,
            "src/host/net/watchdog.h",
            'inline constexpr const char* kSilenceTimeout = "30 s";\n'
            "inline constexpr int kReconnectBackoff = 250;\n",
        )
        self._write(
            root,
            "src/host/net/frame_bounds.h",
            "inline constexpr size_t kMaxWsFrameBytes = 67108864;\n",
        )
        self._write(
            root,
            "src/host/renderer/cache.h",
            "inline constexpr int kShaderCacheBuckets = 256;\n",
        )

    def test_write_then_check_round_trip_and_default_mode(self):
        # Before --write, generated docs/reference/limits.md is missing -> exit 1.
        code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
        self.assertEqual(code, 1)
        self.assertIn(f"{registry.LIMITS_DOC_REL}: generated file is missing", stderr)

        # --write generates docs/reference/limits.md and exits 0.
        code, stdout, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)
        self.assertEqual(stderr, "")
        self.assertIn(registry.LIMITS_DOC_REL, stdout)
        self.assertTrue((self.root / registry.LIMITS_DOC_REL).is_file())

        # Second --write is idempotent.
        code, stdout, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)
        self.assertIn("already up to date", stdout)

        # Targeted --check and default mode pass before full index write; full --write updates index.
        for argv in (
            ["--root", str(self.root), "--check", "limits"],
            ["--root", str(self.root), "limits"],
        ):
            code, _, stderr = self._run_main(argv)
            self.assertEqual(code, 0, stderr)
            self.assertEqual(stderr, "")

        code, stdout, stderr = self._run_main(["--root", str(self.root), "--write"])
        self.assertEqual(code, 0, stderr)
        self.assertIn(registry.REGISTRIES_INDEX_REL, stdout)
        code, _, stderr = self._run_main(["--root", str(self.root), "--check"])
        self.assertEqual(code, 0, stderr)
        self.assertEqual(stderr, "")

    def test_rendered_limits_page_sections_and_formatting(self):
        code, _, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)

        doc = (self.root / registry.LIMITS_DOC_REL).read_text(encoding="utf-8")
        self.assertTrue(
            doc.startswith(
                f"<!-- {registry.gen_banner('limits')} -->\n"
                "# Product Limits\n"
            )
        )

        # All five active class sections appear in order, followed by Retired Limits.
        headings = [
            "## Memory Budgets\n",
            "## Streaming and Paging\n",
            "## Progress Watchdogs and Waits\n",
            "## Input Safety Limits\n",
            "## Tuning Constants\n",
            "## Retired Limits\n",
        ]
        positions = [doc.index(h) for h in headings]
        self.assertEqual(positions, sorted(positions))

        # Verify table rows across classes, derive formatting, floor, env single/list, and retired.
        self.assertIn(
            "| `history_budget` | ram_share (share=0.02), floor 768 MiB | "
            "`CALIPER_HISTORY_BUDGET` | Memory that step history may hold. | "
            "Share of physical RAM; floor is the previous fixed 768 MiB. |",
            doc,
        )
        self.assertIn(
            "| `gpu_working_set_budget` | gpu_working_set (share=0.5) | "
            "`CALIPER_GPU_MEMORY_BYTES`, `CALIPER_MACHINE_RAM_BYTES` |",
            doc,
        )
        self.assertIn(
            "| `scene_batch_stream` | stream_parts (base=64 MiB, cap=512 MiB) | None |",
            doc,
        )
        self.assertIn(
            "| `peer_silence_watchdog` | `30 s` | `CALIPER_SILENCE_TIMEOUT` |",
            doc,
        )
        self.assertIn(
            "| `reconnect_backoff` | exponential_backoff (base=250 ms, cap=5 s) | None |",
            doc,
        )
        self.assertIn(
            "| `max_ws_frame_bytes` | `67108864` | None |",
            doc,
        )
        self.assertIn(
            "| `shader_cache_buckets` | `256` | None |",
            doc,
        )
        self.assertIn(
            "| `legacy_query_row_cap` | `result_cap` | `query_row_paging` | "
            "Former fixed 100k row limit on workspace queries. | "
            "Replaced by cursor paging in PR 3. |",
            doc,
        )

    def test_partial_classes_omit_empty_and_retired_sections(self):
        self._write(
            self.root,
            "registry/limits.toml",
            """\
schema_version = 1

[limit.history_budget]
summary = "Memory that step history may hold."
source = "Share of physical RAM."
status = "active"
class = "memory_budget"
floor = "768 MiB"
derive = { rule = "ram_share", share = 0.02 }
copies = [
    { file = "src/protocol/base/machine_budget.h", pattern = 'kHistoryBudgetRule' },
]
""",
        )
        code, _, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)

        doc = (self.root / registry.LIMITS_DOC_REL).read_text(encoding="utf-8")
        self.assertIn("## Memory Budgets\n", doc)
        self.assertNotIn("## Streaming and Paging", doc)
        self.assertNotIn("## Progress Watchdogs and Waits", doc)
        self.assertNotIn("## Input Safety Limits", doc)
        self.assertNotIn("## Tuning Constants", doc)
        self.assertNotIn("## Retired Limits", doc)

    def test_formula_and_stream_parts_base_cap_allowed(self):
        self._write(
            self.root,
            "registry/limits.toml",
            """\
schema_version = 1

[limit.derived_pool]
summary = "Pool derived from history budget."
source = "Scales with physical RAM."
status = "active"
class = "memory_budget"
derive = { rule = "derived_budget", formula = "max(384 MiB, 50% of history_budget)" }
copies = [
    { file = "src/protocol/base/machine_budget.h", pattern = 'kHistoryBudgetRule' },
]

[limit.scene_parts]
summary = "Streamed scene parts."
source = "Wire protocol 3.2 resource parts."
status = "active"
class = "result_cap"
derive = { rule = "stream_parts", base = "64 MiB", cap = "512 MiB" }
copies = [
    { file = "sdk/python/caliper/_wire_scenes.py", pattern = 'split_update' },
]
""",
        )
        code, _, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)
        code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
        self.assertEqual(code, 0, stderr)

    def test_drift_in_doc_and_copies_exits_one(self):
        code, _, stderr = self._run_main(["--root", str(self.root), "--write", "limits"])
        self.assertEqual(code, 0, stderr)

        # 1. Drifted generated docs/reference/limits.md -> exit 1.
        doc_path = self.root / registry.LIMITS_DOC_REL
        original_doc = doc_path.read_text(encoding="utf-8")
        try:
            doc_path.write_text(original_doc.replace("768 MiB", "512 MiB"), encoding="utf-8")
            code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
            self.assertEqual(code, 1)
            self.assertIn(f"{registry.LIMITS_DOC_REL}: drifted from registry/limits.toml", stderr)
        finally:
            doc_path.write_text(original_doc, encoding="utf-8")

        # 2. Unmatched pattern on derived entry -> exit 1.
        budget_h = self.root / "src/protocol/base/machine_budget.h"
        original_budget = budget_h.read_text(encoding="utf-8")
        try:
            budget_h.write_text("uint64_t metal_working_set_bytes = 0;\n", encoding="utf-8")
            code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
            self.assertEqual(code, 1)
            self.assertIn("src/protocol/base/machine_budget.h: copy pattern", stderr)
            self.assertIn("did not match", stderr)
        finally:
            budget_h.write_text(original_budget, encoding="utf-8")

        # 3. Drifted unnamed capture group on value entry -> exit 1.
        frame_h = self.root / "src/host/net/frame_bounds.h"
        original_frame = frame_h.read_text(encoding="utf-8")
        try:
            frame_h.write_text("inline constexpr size_t kMaxWsFrameBytes = 1024;\n", encoding="utf-8")
            code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
            self.assertEqual(code, 1)
            self.assertIn(
                "src/host/net/frame_bounds.h: max_ws_frame_bytes is '1024', "
                "expected '67108864' from registry/limits.toml",
                stderr,
            )
        finally:
            frame_h.write_text(original_frame, encoding="utf-8")

        # 4. Drifted named (?P<value>...) group on value entry -> exit 1.
        cache_h = self.root / "src/host/renderer/cache.h"
        original_cache = cache_h.read_text(encoding="utf-8")
        try:
            cache_h.write_text("inline constexpr int kShaderCacheBuckets = 128;\n", encoding="utf-8")
            code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
            self.assertEqual(code, 1)
            self.assertIn(
                "src/host/renderer/cache.h: shader_cache_buckets (value) is '128', "
                "expected '256' from registry/limits.toml",
                stderr,
            )
        finally:
            cache_h.write_text(original_cache, encoding="utf-8")

        # 5. Missing copy file -> exit 1.
        cache_h.unlink()
        try:
            code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
            self.assertEqual(code, 1)
            self.assertIn("src/host/renderer/cache.h: file is missing", stderr)
        finally:
            cache_h.write_text(original_cache, encoding="utf-8")

    def test_bad_input_and_ci_rules_exit_two(self):
        def _entry_toml(
            *,
            schema_version: str = "1",
            extra_top: str = "",
            section: str = "limit",
            limit_id: str = "sample_limit",
            limit_class: str = '"memory_budget"',
            summary: str = '"Sample summary."',
            source: str = '"Measured or derived source."',
            status: str = '"active"',
            value_line: str = "",
            derive_line: str = 'derive = { rule = "ram_share", share = 0.02 }\n',
            extra_entry: str = "",
            copies: str = '[{ file = "src/protocol/base/machine_budget.h", pattern = "kHistoryBudgetRule" }]',
        ) -> str:
            return (
                f"schema_version = {schema_version}\n"
                f"{extra_top}"
                f"\n[{section}.{limit_id}]\n"
                f"class = {limit_class}\n"
                f"summary = {summary}\n"
                f"source = {source}\n"
                f"status = {status}\n"
                f"{value_line}"
                f"{derive_line}"
                f"{extra_entry}"
                f"copies = {copies}\n"
            )

        bad_cases = {
            "wrong_schema_version": _entry_toml(schema_version="2"),
            "entries_instead_of_limit": _entry_toml(section="entries"),
            "unknown_top_level_key": _entry_toml(extra_top='extra = "bad"\n'),
            "empty_limit_table": "schema_version = 1\n[limit]\n",
            "bad_limit_id_uppercase": _entry_toml(limit_id="BadLimit"),
            "unknown_entry_key": _entry_toml(extra_entry='typo = "oops"\n'),
            "invalid_class": _entry_toml(limit_class='"unknown_class"'),
            "empty_source": _entry_toml(source='""'),
            "whitespace_source": _entry_toml(source='"   "'),
            "empty_summary": _entry_toml(summary='"  "'),
            "retired_without_replaced_by": _entry_toml(
                status='"retired"', derive_line="", copies="[]"
            ),
            "active_with_replaced_by": _entry_toml(extra_entry='replaced_by = "other"\n'),
            "fixed_string_value_in_memory_budget": _entry_toml(
                limit_class='"memory_budget"',
                value_line='value = "768 MiB"\n',
                derive_line="",
            ),
            "fixed_int_value_in_memory_budget": _entry_toml(
                limit_class='"memory_budget"',
                value_line="value = 805306368\n",
                derive_line="",
            ),
            "fixed_int_value_in_result_cap": _entry_toml(
                limit_class='"result_cap"',
                value_line="value = 100000\n",
                derive_line="",
            ),
            "fixed_string_value_in_result_cap": _entry_toml(
                limit_class='"result_cap"',
                value_line='value = "100000 rows"\n',
                derive_line="",
            ),
            "retired_memory_budget_with_fixed_value": _entry_toml(
                limit_class='"memory_budget"',
                status='"retired"',
                extra_entry='replaced_by = "history_budget"\n',
                value_line='value = "768 MiB"\n',
                derive_line="",
                copies="[]",
            ),
            "active_memory_budget_missing_derive": _entry_toml(
                limit_class='"memory_budget"', derive_line=""
            ),
            "active_result_cap_missing_derive": _entry_toml(
                limit_class='"result_cap"', derive_line=""
            ),
            "active_tuning_missing_value_and_derive": _entry_toml(
                limit_class='"tuning"', derive_line=""
            ),
            "both_value_and_derive": _entry_toml(
                limit_class='"wait"',
                value_line='value = "30 s"\n',
                derive_line='derive = { rule = "silence_watchdog" }\n',
            ),
            "invalid_derive_rule_for_memory_budget": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "cursor_paging" }\n',
            ),
            "invalid_derive_rule_for_result_cap": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "ram_share", share = 0.02 }\n',
            ),
            "fixed_rule_name_in_memory_budget": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "fixed_bytes" }\n',
            ),
            "invalid_derive_rule_for_wait": _entry_toml(
                limit_class='"wait"',
                derive_line='derive = { rule = "not_a_rule" }\n',
            ),
            "forbidden_derive_key_value": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, value = 768 }\n',
            ),
            "forbidden_derive_key_bytes": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, bytes = 768 }\n',
            ),
            "forbidden_derive_key_max_bytes": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, max_bytes = 768 }\n',
            ),
            "forbidden_derive_key_ceiling": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, ceiling = "2 GiB" }\n',
            ),
            "forbidden_derive_key_count": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "cursor_paging", count = 100000 }\n',
            ),
            "forbidden_derive_key_max_rows": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "cursor_paging", max_rows = 100000 }\n',
            ),
            "forbidden_derive_key_max_items": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "retained_ring", max_items = 500 }\n',
            ),
            "smuggled_fixed_bytes_in_ram_share_cap": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, cap = "1 GiB" }\n',
            ),
            "smuggled_fixed_rows_in_cursor_paging": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "cursor_paging", limit = "100000 rows" }\n',
            ),
            "smuggled_int_capacity_in_result_cap": _entry_toml(
                limit_class='"result_cap"',
                derive_line='derive = { rule = "retained_ring", slots = 1024 }\n',
            ),
            "smuggled_int_in_memory_budget": _entry_toml(
                limit_class='"memory_budget"',
                derive_line='derive = { rule = "ram_share", share = 0.02, units = 768 }\n',
            ),
            "share_zero": _entry_toml(
                derive_line='derive = { rule = "ram_share", share = 0.0 }\n'
            ),
            "share_negative": _entry_toml(
                derive_line='derive = { rule = "ram_share", share = -0.05 }\n'
            ),
            "share_gt_one": _entry_toml(
                derive_line='derive = { rule = "ram_share", share = 1.5 }\n'
            ),
            "share_bool": _entry_toml(
                derive_line='derive = { rule = "ram_share", share = true }\n'
            ),
            "share_string": _entry_toml(
                derive_line='derive = { rule = "ram_share", share = "0.02" }\n'
            ),
            "bool_value": _entry_toml(
                limit_class='"tuning"', value_line="value = true\n", derive_line=""
            ),
            "nan_value": _entry_toml(
                limit_class='"tuning"', value_line="value = nan\n", derive_line=""
            ),
            "inf_value": _entry_toml(
                limit_class='"tuning"', value_line="value = inf\n", derive_line=""
            ),
            "empty_floor": _entry_toml(extra_entry='floor = "   "\n'),
            "non_string_floor": _entry_toml(extra_entry="floor = 768\n"),
            "invalid_env_prefix": _entry_toml(extra_entry='env = "HISTORY_BUDGET"\n'),
            "invalid_env_lowercase": _entry_toml(extra_entry='env = "CALIPER_history"\n'),
            "invalid_env_empty_list": _entry_toml(extra_entry="env = []\n"),
            "invalid_env_duplicate": _entry_toml(
                extra_entry='env = ["CALIPER_A", "CALIPER_A"]\n'
            ),
            "invalid_env_bad_list_item": _entry_toml(
                extra_entry='env = ["CALIPER_A", "BAD_B"]\n'
            ),
            "active_empty_copies": _entry_toml(copies="[]"),
            "capture_group_in_derived_copy": _entry_toml(
                copies='[{ file = "src/protocol/base/machine_budget.h", pattern = "kHistoryBudgetRule = ([0-9.]+)" }]'
            ),
            "path_traversal_copy": _entry_toml(
                copies='[{ file = "../outside.h", pattern = "kHistoryBudgetRule" }]'
            ),
        }

        for case_name, toml_text in bad_cases.items():
            with self.subTest(case=case_name):
                self._write(self.root, "registry/limits.toml", toml_text)
                code, _, stderr = self._run_main(["--root", str(self.root), "--check", "limits"])
                self.assertEqual(
                    code, 2, f"{case_name}: expected exit 2, got {code}; stderr={stderr!r}"
                )
                self.assertIn("registry: ", stderr)
