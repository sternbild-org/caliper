"""Only a complete, newer compiler archive on the default branch can replace an archive."""
import json
import os
import tempfile
import unittest
from contextlib import redirect_stdout
from io import BytesIO, StringIO
from pathlib import Path
from unittest.mock import patch
from urllib.parse import parse_qs, urlsplit

import yaml

from tools.ci import replaced_compiler_archives as archives

ROOT = Path(__file__).resolve().parents[3]
REF = "refs/heads/main"
PUSH = "a" * 40
OLD = "b" * 40
LATER = "c" * 40
MAC = "macOS-ARM64-macos-build"
LINUX = "Linux-ARM64-linux-build"


def archive(number, group=MAC, commit=OLD, *, ref=REF, day=1):
    return dict(id=number, ref=ref, key=f"{archives.PREFIX}{group}-{commit}",
                created_at=f"2026-12-{day:02}T12:00:00Z", size_in_bytes=number * 100)


class CompilerArchivesTest(unittest.TestCase):
    def test_prefix_matches_the_compiler_and_both_restore_inputs(self):
        action = ROOT / ".github/actions/compiler-cache/action.yml"
        steps = yaml.load(action.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["runs"]["steps"]
        version, = (step["with"]["version"] for step in steps if "version" in step.get("with", {}))
        restore, = (step["with"] for step in steps if step.get("id") == "restore")
        self.assertEqual(archives.PREFIX, f"sccache-{version}-")
        prefix = archives.PREFIX + "${{ runner.os }}-${{ runner.arch }}-${{ inputs.configuration || github.job }}-"
        self.assertEqual(restore["restore-keys"], prefix)
        self.assertEqual(restore["key"], prefix + "${{ github.sha }}")

    def setUp(self):
        temp = self.enterContext(tempfile.TemporaryDirectory())
        self.enterContext(patch.dict(os.environ, GITHUB_REPOSITORY="test/project", GITHUB_REF=REF,
                                     GITHUB_SHA=PUSH, GH_TOKEN=Path(temp).name))
        self.output = self.enterContext(redirect_stdout(StringIO()))
        client = self.enterContext(patch.object(archives, "HTTPSConnection")).return_value
        client.request.side_effect = self.request
        self.response = client.getresponse
        self.pages = []
        self.page_errors = {}
        self.later = []
        self.deletes = {}
        self.calls = []

    def request(self, method, target, *, headers):
        """An unlisted ID, a key delete or any other unexpected request fails the test."""
        url = urlsplit(target)
        query = parse_qs(url.query)
        endpoint = url.path.removeprefix("/repos/test/project/")
        self.calls.append((method, endpoint))
        status, data, more = 200, {}, False
        if method == "GET" and endpoint == "actions/caches":
            self.assertEqual(query["ref"], [REF])
            self.assertEqual(query["key"], [archives.PREFIX])
            page = int(query["page"][0])
            status = self.page_errors.get(page, 200)
            data = dict(total_count=sum(map(len, self.pages)), actions_caches=self.pages[page - 1])
            more = page < len(self.pages)
        elif method == "GET" and endpoint == f"compare/{PUSH}...main":
            data = dict(status="ahead" if self.later else "identical", commits=[dict(sha=s) for s in self.later])
        elif method == "DELETE":
            self.assertFalse(query)
            self.assertIn(endpoint, {f"actions/caches/{row['id']}" for page in self.pages for row in page})
            status = self.deletes.pop(int(endpoint.split("/")[-1]))
        else:
            self.fail("Unexpected GitHub call")
        body = BytesIO(json.dumps(data).encode())
        body.status = status
        body.getheader = lambda name, default: 'rel="next"' if name == "Link" and more else default
        self.response.return_value = body

    def test_all_pages_precede_delete_and_each_group_keeps_its_newest_archive(self):
        self.pages = [[archive(1), archive(2, LINUX, PUSH, day=2), archive(3, ref="refs/pull/4/merge")],
                      [archive(4, commit=PUSH, day=3), archive(5, LINUX), archive(6, commit=LATER, day=2)]]
        self.deletes = {1: 204, 5: 204, 6: 204}
        archives.main()
        self.assertEqual(self.calls[:2], [("GET", "actions/caches")] * 2)
        self.assertFalse(self.deletes)
        self.assertIn(f"{MAC} deleted 2 archives (700 bytes)", self.output.getvalue())
        self.assertIn(f"{LINUX} deleted 1 archive (500 bytes)", self.output.getvalue())

    def test_a_failed_list_stops_before_any_delete(self):
        self.pages = [[archive(1), archive(2, commit=PUSH, day=2)], []]
        self.page_errors[2] = 404
        with self.assertRaisesRegex(SystemExit, "GET actions/caches.*404"):
            archives.main()
        self.assertEqual(self.calls, [("GET", "actions/caches")] * 2)

    def test_similar_names_and_invalid_keys_do_not_supply_candidates(self):
        short = "macOS-ARM64-macos-release"
        long = short + "-long"
        self.pages = [[archive(1, short), archive(2, long, PUSH, day=2), archive(3, long),
                       archive(4, long, OLD[:-1]), archive(5, long, OLD + "0"),
                       archive(6, long, "x" * 40), archive(7, long, ref=REF + "-next")]]
        for name in ("other-" + long, "sccache-v0.0.0-" + long, archives.PREFIX + "Linux-X64-linux-build",
                     archives.PREFIX + "other-ARM64-macos-build", archives.PREFIX + "macOS-ARM64-"):
            for commit, day in ((OLD, 1), (PUSH, 2)):
                row = archive(len(self.pages[0]) + 1, day=day)
                row["key"] = name + "-" + commit
                self.pages[0].append(row)
        self.deletes = {3: 204}
        archives.main()
        self.assertFalse(self.deletes)

    def test_no_id_breaks_a_creation_time_tie(self):
        self.pages = [[archive(1), archive(2, commit=PUSH, day=2), archive(3, commit=LATER, day=2)]]
        self.deletes = {1: 204}
        archives.main()
        self.assertFalse(self.deletes)

    def test_a_missing_save_protects_the_group_even_when_it_has_two_archives(self):
        self.pages = [[archive(1), archive(2, commit=LATER, day=2)]]
        archives.main()
        self.assertEqual(self.calls[-1], ("GET", f"compare/{PUSH}...main"))
        self.assertIn(f"{MAC} deleted 0 archives (0 bytes)", self.output.getvalue())

    def test_a_later_default_branch_save_also_replaces_older_archives(self):
        group = "Windows-X64-windows"
        self.pages = [[archive(1, group), archive(2, group, LATER, day=2)]]
        self.later = [LATER]
        self.deletes = {1: 204}
        archives.main()
        self.assertFalse(self.deletes)

    def test_independent_workflows_keep_their_newest_complete_archive(self):
        for group in ("macOS-ARM64-asan-all", "macOS-ARM64-tsan-main", "Linux-ARM64-linux-asan",
                      "Linux-ARM64-linux-tsan", "macOS-ARM64-wheel"):
            with self.subTest(group=group):
                self.pages = [[archive(1, group), archive(2, group, LATER, day=2)]]
                self.deletes = {1: 204}
                archives.main()
                self.assertFalse(self.deletes)

    def test_another_run_can_delete_first(self):
        self.pages = [[archive(1), archive(2, commit=LATER), archive(3, commit=PUSH, day=2)]]
        self.deletes = {1: 404, 2: 204}
        archives.main()
        self.assertFalse(self.deletes)
        self.assertIn(f"{MAC} deleted 1 archive (200 bytes)", self.output.getvalue())

    def test_a_failed_delete_names_the_call_and_stops(self):
        self.pages = [[archive(1), archive(2, commit=LATER), archive(3, commit=PUSH, day=2)]]
        self.deletes = {1: 500, 2: 204}
        with self.assertRaisesRegex(SystemExit, "DELETE actions/caches/1.*500"):
            archives.main()
        self.assertEqual(self.deletes, {2: 204})
