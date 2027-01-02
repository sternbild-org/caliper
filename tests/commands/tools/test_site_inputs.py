"""Check the shared inputs of documentation builds, deployment and source checks."""

import re
import sys
import tempfile
import unittest
from contextlib import chdir
from pathlib import Path
from unittest.mock import patch

import yaml

from tools.ci import check_public_output
from tools.docs import bound_examples
from tools.docs import generate_packages_reference as packages
from tools.site import check_site

ROOT = Path(__file__).resolve().parents[3]


def configuration(path):
    return yaml.load((ROOT / path).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)


class SiteInputsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mkdocs = configuration("mkdocs.yml")
        steps = configuration(".github/workflows/pages.yml")["jobs"]["deploy"]["steps"]
        cls.commands = [line for step in steps for line in step.get("run", "").splitlines()]

    def test_manifest_changes_rebuild_the_package_reference(self):
        # Review, deployment and local preview have different scopes but read the same manifests.
        sources = (packages.PYPROJECT_REL, packages.GITMODULES_REL, packages.CMAKE_DEPS_REL,
                   packages.WEB_PACKAGE_REL, packages.EMSCRIPTEN_VERSION_REL, packages.VERSIONS_REL)
        workflows = dict(bound_examples.workflow_sources(ROOT))
        for source in sources:
            owner = f"tools/docs/generate_packages_reference.py reads {source}"
            with self.subTest(source=source):
                self.assertTrue(any(Path(source).is_relative_to(item) for item in self.mkdocs["watch"]), owner)
                for name, paths in workflows.items():
                    self.assertIn(source, paths, f"{name} must cover the file that {owner}")

    def test_pages_and_the_public_check_use_the_mkdocs_output(self):
        docs = Path(self.mkdocs["site_dir"])
        self.assertIn(f"cp -r {docs.as_posix()} _pages/docs", self.commands, "mkdocs.yml site_dir")
        # Check the actual root selection without running the generators or reading the commit stream.
        with patch.object(sys, "stdin"), patch.object(check_public_output, "check_inputs"), \
                patch.object(check_public_output, "build"), patch.object(check_public_output, "check_output") as check:
            check_public_output.main()
        self.assertIn(docs, [call.args[0] for call in check.call_args_list], "mkdocs.yml site_dir")
        loader = check_public_output.PLACEHOLDERS["web_user"][1]
        self.assertTrue(loader.is_relative_to(docs), "mkdocs.yml site_dir")

    def test_link_check_follows_a_change_of_output_directory(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(check_site, "ROOT", Path(temp)), \
                patch.object(sys, "argv", ["check_site.py"]), patch.object(check_site, "check_links") as links:
            (Path(temp) / "mkdocs.yml").write_text("site_dir: output\nextra: {homepage: /}\n", encoding="utf-8")
            # Stop at the link check. The JavaScript parser runs after it.
            links.side_effect = StopIteration
            with self.assertRaises(StopIteration):
                check_site.main()
            self.assertEqual(links.call_args.args[1], Path(temp) / "output", "mkdocs.yml site_dir")

    def test_public_checks_exclude_only_the_inputs_removed_by_pages(self):
        owner = ".github/workflows/pages.yml deploy"
        command, = [line for line in self.commands if line.startswith("rm -rf _pages/")]
        excluded = {Path(value).relative_to("_pages").as_posix() for value in command.split()[2:]}
        self.assertEqual(check_site.EXCLUDED, excluded, owner)
        # Include the bytecode directory even on a clean checkout. Only a top-level exclusion applies.
        with tempfile.TemporaryDirectory() as temp, chdir(temp), patch.object(check_public_output, "check_text") as read:
            site = Path("site")
            for name in excluded | {"index.html", "assets"}:
                path = site / name
                if not path.suffix:
                    path /= "index.html"
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("page", encoding="utf-8")
            check_public_output.check_output(site, ("",), "site")
            self.assertCountEqual([call.args[2] for call in read.call_args_list],
                                  [site / "index.html", site / "assets/index.html"], owner)

    def test_include_check_uses_the_verified_chromium_sources(self):
        source = "tools/boundaries/includes/install.sh"
        folder, = re.findall(r"^dest=(\S+)$", (ROOT / source).read_text(encoding="utf-8"), re.MULTILINE)
        jobs = configuration(".github/workflows/boundaries.yml")["jobs"]
        cache, = [step["with"] for job in jobs.values() for step in job.get("steps", []) if step.get("id") == "checkdeps"]
        self.assertEqual(cache["path"], f"{folder}/*.py", source)
        self.assertIn(f"hashFiles('{source}')", cache["key"])
        reader = (ROOT / "tools/boundaries/includes/check.py").read_text(encoding="utf-8")
        self.assertIn(f'sys.path.insert(0, str(Path("{folder}").resolve()))', reader, source)
