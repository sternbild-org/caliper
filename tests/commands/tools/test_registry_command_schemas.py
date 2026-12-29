"""Check command documents and the subset that the command layer can read."""

import json
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator
from referencing import Registry, Resource

from tools.registry import registry, registry_commands, registry_events

ROOT = Path(__file__).resolve().parents[3]


def check_document(document):
    Draft202012Validator.check_schema(document)
    resource = Resource.from_contents(document)
    resolver = Registry().resolver_with_root(resource)

    # Validation visits only the branches that a value selects. Check the rest too.
    def resolve(schema):
        if isinstance(schema.contents, dict) and "$ref" in schema.contents:
            resolver.lookup(schema.contents["$ref"])
        for child in schema.subresources():
            resolve(child)

    resolve(resource)


class CommandDocuments(unittest.TestCase):
    def setUp(self):
        self.data = registry.load_registry(ROOT, "commands")

    def test_command_documents_and_examples(self):
        for name, document in registry_commands.fragment_schemas(self.data, documents=True).items():
            with self.subTest(definition=name):
                check_document(document)
        for command in registry_commands.build(self.data, documents=True):
            for key in ("args", "result", "job_result"):
                with self.subTest(command=command.name, key=key):
                    document = getattr(command, key)
                    if document is not None:
                        check_document(document)
            validator = Draft202012Validator(command.args)
            for example in command.examples:
                with self.subTest(command=command.name, example=example):
                    validator.validate(example)

    def test_only_reachable_definitions_travel_with_the_document(self):
        self.data["defs"]["alias"] = '{"$ref": "#/$defs/id"}'
        row = self.data["commands"][0]
        row["result"] = json.dumps({"$ref": "#/$defs/alias", "description": "Short ID.",
                                    "title": "ID", "default": "a", "maxLength": 1})
        doc = registry_commands.build(self.data, documents=True)[0].result
        self.assertEqual(set(doc["$defs"]), {"alias", "id"})
        self.assertEqual(doc["$defs"]["alias"], {"$ref": "#/$defs/id"})
        self.assertTrue(Draft202012Validator(doc).is_valid("a"))
        self.assertFalse(Draft202012Validator(doc).is_valid("ab"))
        self.assertFalse(Draft202012Validator(doc).is_valid("1"))
        expanded = registry_commands.build(self.data)[0].result
        self.assertEqual(expanded, {**doc["$defs"]["id"], "title": "ID", "description": "Short ID.",
                                    "default": "a", "maxLength": 1})

    def test_patch_uses_the_expanded_source(self):
        self.data["defs"]["record"] = json.dumps({
            "type": "object", "required": ["id", "name"],
            "properties": {"id": {"type": "integer"}, "name": {"$ref": "#/$defs/id"}},
        })
        self.data["patches"]["edit"] = "record"
        self.data["commands"][0]["result"] = '{"$ref": "#/$defs/edit"}'
        doc = registry_commands.build(self.data, documents=True)[0].result
        patch = doc["$defs"]["edit"]
        self.assertEqual(patch["required"], [])
        self.assertNotIn("id", patch["properties"])
        self.assertTrue(Draft202012Validator(doc).is_valid({"name": None}))
        self.assertFalse(Draft202012Validator(doc).is_valid({"name": 1}))

    def test_reference_syntax_in_data_is_literal(self):
        literal = {"$ref": "data", "$use": "id"}
        self.data["commands"][0]["result"] = json.dumps({
            "type": "object", "default": literal, "enum": [literal], "properties": {"$ref": {"type": "string"}},
        })
        schema = registry_commands.build(self.data)[0].result
        self.assertEqual(schema["default"], literal)
        self.assertEqual(schema["enum"], [literal])
        self.assertEqual(schema["properties"]["$ref"], {"type": "string"})

    def test_unsupported_keywords_name_the_command_and_schema(self):
        row = self.data["commands"][0]
        for key, value in (("$use", "id"), ("$patch", "bind"), ("const", 1), ("misspelled", 1)):
            with self.subTest(key=key):
                row["result"] = json.dumps({"type": "array", "items": {key: value}})
                with self.assertRaisesRegex(ValueError, row["name"] + " result") as error:
                    registry_commands.build(self.data)
                self.assertIn(key, str(error.exception))

    def test_reference_must_name_a_local_definition(self):
        row = self.data["commands"][0]
        for ref in (None, "id", "other#/$defs/id", "#/$defs/absent", "#/$defs/id/type"):
            with self.subTest(ref=ref):
                row["result"] = json.dumps({"$ref": ref})
                with self.assertRaisesRegex(ValueError, row["name"] + " result.*definition"):
                    registry_commands.build(self.data)

    def test_constraints_must_narrow_the_definition(self):
        row = self.data["commands"][0]
        schema = json.loads(self.data["defs"]["id"])
        for key, value in (("maxLength", schema["maxLength"] + 1), ("maxLength", schema["maxLength"]),
                           ("minLength", 0), ("type", "string"), ("pattern", ".*")):
            with self.subTest(key=key, value=value):
                row["result"] = json.dumps({"$ref": "#/$defs/id", key: value})
                with self.assertRaisesRegex(ValueError, row["name"] + " result.*" + key):
                    registry_commands.build(self.data)

    def test_reference_bounds_apply_to_the_expanded_type(self):
        for kind, lower, upper in (("integer", "minimum", "maximum"), ("string", "minLength", "maxLength"),
                                   ("array", "minItems", "maxItems")):
            with self.subTest(kind=kind):
                definitions = {"value": {"type": kind, lower: 0, upper: 3}}
                ref = {"$ref": "#/$defs/value", lower: 1, upper: 2}
                self.assertEqual(registry_commands.check_schema(ref, "value", definitions),
                                 {"type": kind, lower: 1, upper: 2})

    def test_event_kind_needs_a_definition_reference(self):
        events = self.data["_events"]
        events["envelope"]["kind"] = {"$use": "event_kind"}
        with self.assertRaisesRegex(ValueError, "envelope.kind"):
            registry_events.codec(events)

    def test_definition_and_patch_tables_are_required(self):
        for key in ("defs", "patches"):
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, key):
                registry_commands.validate({**self.data, key: []})

    def test_invalid_definitions_fail_even_without_a_caller(self):
        for name, schema in (("probe", "{}"), ("bad", '{"$ref": "#/$defs/bad"}'),
                             ("bad", '{"$use": "id"}'), ("bad", "not JSON"), ("bad", 1)):
            with self.subTest(name=name, schema=schema):
                self.data["defs"][name] = schema
                with self.assertRaisesRegex(ValueError, name):
                    registry_commands.fragment_schemas(self.data)
                del self.data["defs"][name]

    def test_patch_needs_a_unique_name_and_an_object_source(self):
        for name, source in (("probe", "bind"), ("id", "bind"), ("edit", "absent"), ("edit", "id")):
            with self.subTest(name=name, source=source):
                self.data["patches"][name] = source
                with self.assertRaisesRegex(ValueError, name):
                    registry_commands.build(self.data)
                del self.data["patches"][name]

    def test_command_layer_restrictions_survive_expansion(self):
        for bad, message in (
            (False, "object"),
            ({"type": ["string", "null"]}, "anyOf"),
            ({"type": "text"}, "unknown type"),
            ({"anyOf": [{}]}, "alternatives"),
            ({"oneOf": [{}, {}], "type": "object"}, "alternatives"),
            ({"type": "number", "maxLength": 1}, "maxLength"),
            ({"minimum": 0}, "no constraint"),
            ({"type": "object", "required": ["missing"]}, "missing"),
        ):
            with self.subTest(bad=bad):
                self.data["commands"][0]["result"] = json.dumps(bad)
                with self.assertRaisesRegex(ValueError, message):
                    registry_commands.build(self.data)

    def test_arguments_must_be_an_object(self):
        self.data["commands"][0]["args"] = '{"type": "string"}'
        with self.assertRaisesRegex(ValueError, "arguments are one object"):
            registry_commands.build(self.data)

    def test_schema_depth_limit(self):
        schema = {}
        # CommandSchemaLimits::max_schema_depth permits 32 levels.
        for _ in range(33):
            schema = {"type": "array", "items": schema}
        self.data["commands"][0]["result"] = json.dumps(schema)
        with self.assertRaisesRegex(ValueError, "too deeply"):
            registry_commands.build(self.data)

    def test_unknown_registry_values_name_the_schema(self):
        row = self.data["commands"][0]
        for source in ("versions", "defaults", "limits", "other"):
            with self.subTest(source=source):
                row["result"] = '{"type": "number", "minimum": ${' + source + '.missing}}'
                with self.assertRaisesRegex(ValueError, row["name"] + " result"):
                    registry_commands.build(self.data)
