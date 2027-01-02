"""Check the generated Caliper API document with the OpenAPI 3.1 validator."""

import contextlib
import copy
import io
import json
import tempfile
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator
from openapi_spec_validator import OpenAPIV31SpecValidator

from tools.registry import registry, registry_openapi


class CaliperApiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = Path(__file__).resolve().parents[3]
        cls.commands = registry.load_registry(cls.root, "commands")
        cls.spec = json.loads(registry_openapi.render(cls.commands))

    def test_openapi_title_follows_the_product_name(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            names = root / "registry/names.toml"
            names.parent.mkdir()
            text = (self.root / "registry/names.toml").read_text(encoding="utf-8")
            names.write_text(text.replace('title = "Caliper API"', 'title = "Sample API"'), encoding="utf-8")
            document = json.loads(registry_openapi.render(self.commands, root))
            self.assertEqual(document["info"]["title"], "Sample API")

    def test_post_operations_follow_the_command_table(self):
        self.assertEqual(
            [item["post"]["operationId"] for item in self.spec["paths"].values()],
            [row["name"] for row in self.commands["commands"]],
        )

    def test_the_check_refuses_an_absent_or_different_document(self):
        with tempfile.TemporaryDirectory() as directory:
            published = Path(directory) / "caliper-api.openapi.json"
            check = ["--check", str(published)]
            with contextlib.redirect_stderr(io.StringIO()) as output:
                self.assertEqual(registry_openapi.main(check), 1)
                published.write_text(registry_openapi.render(self.commands), encoding="utf-8")
                self.assertEqual(registry_openapi.main(check), 0)
                changed = copy.deepcopy(self.spec)
                changed["paths"].popitem()
                published.write_text(json.dumps(changed, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
                self.assertEqual(registry_openapi.main(check), 1)
        self.assertIn("published no OpenAPI document", output.getvalue())
        self.assertIn("differs from registry/commands.toml", output.getvalue())

    def test_command_document_conforms_to_openapi_3_1(self):
        OpenAPIV31SpecValidator(self.spec).validate()

    def test_command_schemas_conform_to_json_schema_2020_12(self):
        # OpenAPI checks the shape of a Schema Object but leaves its keywords to the dialect.
        for path, item in self.spec["paths"].items():
            with self.subTest(path=path):
                content = item["post"]["requestBody"]["content"]
                Draft202012Validator.check_schema(content["application/json"]["schema"])
        for name, schema in self.spec["components"]["schemas"].items():
            with self.subTest(name=name):
                Draft202012Validator.check_schema(schema)
