"""Check schema refusals before a comparison with generated files."""

import contextlib
import io
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.registry import registry

ROOT = Path(__file__).resolve().parents[3]


class CommandSchemaRefusals(unittest.TestCase):
    def check_definition(self, schema, diagnostic):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copytree(ROOT / "registry", root / "registry")
            source = root / "registry/commands.toml"
            # An unused definition cannot cause drift in a generated command.
            text = source.read_text(encoding="utf-8")
            entry = f"unused = '{json.dumps(schema)}'"
            source.write_text(text.replace("[defs]", f"[defs]\n{entry}"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, diagnostic):
                registry.check_registries(root, ["commands"], include_index=False)

    def test_negative_length_fails_the_meta_schema(self):
        self.check_definition({"type": "string", "minLength": -1}, "unused.*minLength")

    def test_project_keyword_is_not_a_reference(self):
        self.check_definition({"$use": "id"}, r"unused.*\$use")

    def test_valid_keyword_outside_the_command_subset(self):
        self.check_definition({"type": "integer", "const": 1}, "unused.*const")


class RegistryCheckMode(unittest.TestCase):
    option = "--without-json-schema-documents"

    def test_default_check_requires_jsonschema(self):
        with patch.dict(sys.modules, {"jsonschema": None}):
            with self.assertRaisesRegex(ModuleNotFoundError, "jsonschema"):
                registry.main(["--check", "commands"])
            self.assertEqual(registry.main(["--check", self.option, "commands"]), 0)

    def test_document_option_applies_only_to_check(self):
        for mode in ("--write", "--check-retired", "--retired-uses"):
            with self.subTest(mode=mode), contextlib.redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(registry.main([mode, self.option]), 2)
                self.assertIn(f"{self.option} applies only to --check", errors.getvalue())

    def test_subset_and_drift_errors_are_identical_in_both_modes(self):
        def check(name, diagnostic):
            results = []
            for options in ([], [self.option]):
                with contextlib.redirect_stderr(io.StringIO()) as errors:
                    code = registry.main(["--check", name, *options])
                self.assertNotEqual(code, 0)
                self.assertIn(diagnostic, errors.getvalue())
                results.append((code, errors.getvalue()))
            self.assertEqual(*results)

        data = registry.load_registry(ROOT, "commands")
        with patch.object(registry, "load_registry", return_value=data):
            data["defs"]["unused"] = '{"type":"integer","const":1}'
            check("commands", "definition unused: uses const")
            del data["defs"]["unused"]
            data["commands"][0]["result"] = '{"type":"object","required":["missing"]}'
            check("commands", "requires missing, which it does not describe")

        # Change only the file under test and leave the checkout intact.
        read = Path.read_text
        for path, text, diagnostic in (
            (registry.VERSIONS_CPP_REL, "stale", "drifted from registry/versions.toml"),
            ("sdk/js/package.json", '  "version": "stale",', "product (value) is 'stale'"),
        ):
            def changed(file, **kwargs):
                return text if file == ROOT / path else read(file, **kwargs)

            with self.subTest(path=path), patch.object(Path, "read_text", changed):
                check("versions", diagnostic)
