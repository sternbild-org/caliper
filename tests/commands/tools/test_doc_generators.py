"""Unit tests for generate_piece_reference.py, generate_packages_reference.py, and generate_examples_docs.py."""

import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from xml.etree import ElementTree

import markdown
from mkdocs.config import load_config

HERE = Path(__file__).resolve().parents[3] / "tools"
sys.path.insert(0, str(HERE / "docs"))
sys.path.insert(0, str(HERE / "registry"))

import generate_examples_docs as gen_examples
import generate_packages_reference as gen_pkgs
import generate_piece_reference as gen_piece
import registry
import registry_binding
import registry_command_bindings
import registry_command_docs
import registry_command_types
import registry_commands
import registry_events
import registry_examples


class TableCellTest(unittest.TestCase):
    def test_code_and_plain_text_keep_their_values_on_the_site(self):
        site = load_config(config_file=str(HERE.parent / "mkdocs.yml"))
        plain = "left | right"

        def check(writer, source, expected, code):
            with self.subTest(writer=writer, value=value):
                html = markdown.markdown(source, extensions=site.markdown_extensions,
                                         extension_configs=site.mdx_configs)
                first_table = re.search(r"<table>.*?</table>", html, re.S)
                self.assertIsNotNone(first_table)
                table = ElementTree.fromstring(first_table[0])
                cells = table.findall("./tbody/tr/td")
                self.assertEqual(["".join(cell.itertext()) for cell in cells], expected)
                self.assertEqual([span.text for span in table.iter("code")], code)

        # A pattern can supply its own backslash before a literal pipe.
        for value in ("a|b|c", "a`b", "a`b|c", r"a\|b|c"):
            for writer, cell, text in (
                ("registry", registry.md_code(value), registry.md_cell(plain)),
                ("packages", gen_pkgs.md_code(value), gen_pkgs.md_cell(plain)),
                ("source link", registry_binding._github_link(value), registry_binding._md_cell(plain)),
            ):
                check(writer, f"| Code | Text |\n|---|---|\n| {cell} | {text} |", [value, plain], [value])

            term = {"term": registry.md_code(value), "summary": plain}
            check("glossary", registry.render_names_glossary_terms({"terms": {"item": term}}),
                  [value, plain], [value])
            field = {"type": "string", "pattern": value, "enum": [value], "description": plain}
            schema = {"properties": {value: field}}
            quoted = json.dumps(value)
            check("command", "\n".join(registry_command_docs._schema_table(schema)),
                  [f"$.{value}", "Optional", f"one of {quoted}, pattern {quoted}", plain],
                  [f"$.{value}", quoted, quoted])

            definitions = {name: {} for name, _, _ in gen_piece.SCHEMA_SECTIONS}
            definitions["piece"] = {"properties": {value: {"$ref": value, "pattern": value, "description": plain}}}
            piece = gen_piece.render_markdown(dict(defs=definitions, limits=[], arrays={}, enums=[],
                                                   codes=[], bindings=[], used_in_checks=set()))
            check("piece", piece, [value, value, "No", f"pattern {value}; {plain}"], [value, value, value])
            card = gen_piece.render_call_card(f"declare ui: {{\n    item: {value}\n}}", ["viridis", "magma"])
            check("call card", card, ["ui.item", value], ["ui.item", value])
            self.assertIn("`viridis`, `magma`.", card.splitlines())

            events = {"kinds": {"job": [value]}, "causes": {"job": plain},
                      "records": {"job": {}}, "meanings": {"job": {}}, "ends": [],
                      "fields": {"end": {}, value: {"description": plain, "enum": [value]}}}
            check("event kinds", registry_events.kind_table(events), ["job", plain, value], ["job", value])
            check("event fields", registry_events.reference(events),
                  ["job", value, f"{plain} Values are {value}."], ["job", value, value])

    def test_call_card_names_the_option_type_that_a_script_declares(self):
        card = gen_piece.render_call_card("declare ui: {\n    draw: (opts: readonly<DrawOpts>?) -> (),\n}",
                                          ["greys", "cividis"])
        self.assertIn("(opts: DrawOpts?) -> ()", card)
        self.assertIn("`greys`, `cividis`.", card.splitlines())

    def test_draw_pass_type_alternatives_share_one_cell(self):
        parsed, problems = gen_piece.load_and_check(HERE.parent)
        self.assertEqual(problems, [])
        draw_pass = parsed["defs"]["piece_draw_pass"]
        types = draw_pass["properties"]["instances"]["type"]
        required = "Yes" if "instances" in draw_pass["required"] else "No"

        site = load_config(config_file=str(HERE.parent / "mkdocs.yml"))
        html = markdown.markdown(gen_piece.render_markdown(parsed), extensions=site.markdown_extensions,
                                 extension_configs=site.mdx_configs)
        rows = re.findall(r"<tr>.*?</tr>", html, re.S)
        row = next(row for row in rows if "<code>instances</code>" in row)
        cells = ElementTree.fromstring(row).findall("td")
        self.assertEqual(["".join(cell.itertext()) for cell in cells],
                         ["instances", " | ".join(types), required, "None"])
        self.assertEqual([span.text for span in cells[1].findall("code")], types)


class McpGeneratorTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        folder = self.root / "registry"
        folder.mkdir()
        for name in ("commands", "versions", "codes", "events", "limits"):
            source = HERE.parent / "registry" / f"{name}.toml"
            (folder / source.name).write_bytes(source.read_bytes())
        schema = self.root / gen_piece.SCHEMA_REL
        schema.parent.mkdir(parents=True)
        schema.write_bytes((HERE.parent / gen_piece.SCHEMA_REL).read_bytes())
        registry.write_registries(self.root, ["commands"])
        self.out = self.root / registry_command_docs.REFERENCE_REL

    def test_write_and_check_passes(self):
        rendered = self.out.read_text(encoding="utf-8")
        for text in ("`app_info`", "`history.undo`", "`tool_schema`", "Effect", "Flags",
                     "Parameters", "Summary", "code-conventions.md#generated-files-and-manual-mirrors",
                     "[Caliper MCP](../agents/mcp-server.md)", "[Caliper API](../agents/http-api.md)"):
            self.assertIn(text, rendered)
        data = registry.load_registry(self.root, "commands")
        self.assertIn(data["commands"][0]["brief"], rendered)
        self.assertNotIn("the host", data["groups"]["events"]["summary"])
        self.assertEqual(registry.check_registries(self.root, ["commands"]), [])

    def test_type_lists_are_refused_in_command_and_event_schemas(self):
        bad = {"type": "array", "items": {"type": ["string", "null"]}}
        with self.assertRaisesRegex(ValueError, "anyOf"):
            registry_commands.check_schema(bad, "args")
        data = registry.load_registry(self.root, "events")
        data["fields"]["index"] = bad
        with self.assertRaisesRegex(ValueError, "anyOf"):
            registry_events.validate(data)

    def test_each_command_has_a_section_with_its_arguments_and_codes(self):
        data = registry.load_registry(self.root, "commands")
        page = self.out.read_text(encoding="utf-8")
        summaries = {row["name"]: row["summary"] for row in data["commands"]}
        codes = registry.load_registry(self.root, "codes")["entries"]
        for command in registry_commands.build(data):
            title = f"### `{command.name}`"
            self.assertEqual(page.count(title), 1)
            section = page.split(title)[1].split("\n### ")[0]
            for key in command.args["properties"]:
                self.assertIn(f"| `$.{key}` |", section)
            for word in re.findall(r"[\w.]+", summaries[command.name]):
                if (code := word.rstrip(".")) in codes:
                    self.assertIn(f"`{code}`", section)
        self.assertIn("`$.transform[*].start`", page)
        self.assertIn("maxLength `", page)
        for group in ("approval", "chat", "page"):
            self.assertIn("## " + data["groups"][group]["title"], page)
            title = data["groups"][group]["title"]
            data["groups"][group]["title"] = ""
            with self.assertRaisesRegex(ValueError, "title"):
                registry_commands.validate(data)
            data["groups"][group]["title"] = title

    def test_snapshot_frame_keeps_required_keys_without_a_value_schema(self):
        data = registry.load_registry(self.root, "commands")
        snapshot = next(row for row in registry_commands.build(data) if row.name == "page.snapshot")
        frame = snapshot.value_schema["properties"]["frame"]
        fields = registry_command_types.read(frame).fields
        self.assertEqual({f.name for f in fields if f.required}, set(frame["required"]))
        for field in fields:
            if field.name not in frame.get("properties", {}):
                self.assertEqual(field.type.kind, "any", field.name)

    def test_group_count_covers_session_only_commands(self):
        data = registry.load_registry(self.root, "commands")
        data["commands"] = [row for row in data["commands"] if row["name"] in ("app.info", "history.undo")]
        rendered = registry_command_docs.render_reference(data)
        self.assertIn("defines 2 commands across 2 groups: 1 MCP tools for agents and 1 session-only commands.", rendered)

    def test_former_name_stays_with_its_row(self):
        data = registry.load_registry(self.root, "commands")
        row = next(row for row in data["commands"] if row["name"] == "panel.data")
        release = data["_versions"]["entries"]["product"]["value"]
        row["former_names"] = [{"name": "plot.data", "since": release}]
        registry_commands.validate(data)
        self.assertIn('{"plot.data", "panel.data"},', registry_commands.render_former_names_header(data))
        self.assertNotIn("plot.data", registry_commands.render_table_json(data))
        self.assertIn("Former names include `plot.data`.", registry_command_docs.render_reference(data))
        later = f"{int(release.split('.')[0]) + 1}.0.0"
        for bad, why in ((("panel.create", release), "twice"), (("no dot", release), "former name"),
                         (("plot.data", later), "release"), (("plot.data", "3.2"), "release")):
            row["former_names"] = [{"name": bad[0], "since": bad[1]}]
            with self.assertRaisesRegex(ValueError, why):
                registry_commands.validate(data)
                registry_commands.build(data)

    def test_limited_callers_reach_the_api_header_and_the_reference(self):
        data = registry.load_registry(self.root, "commands")
        row = next(row for row in data["commands"] if row["name"] == "panel.data")
        row["callers"] = ["session"]
        viewer, session = registry_commands.render_callers_header(data).split("kSessionCommands")
        self.assertNotIn('"panel.data"', viewer)
        self.assertIn('"panel.data"', session)
        page = registry_command_docs.render_reference(data)
        section = page.split("### `panel.data`\n")[1].split("\n### ")[0]
        self.assertIn("**Callers** Person, Agent, Browser session\n", section)
        for bad in (["unknown"], ["session", "viewer"], ["viewer", "viewer"], "viewer"):
            row["callers"] = bad
            with self.assertRaisesRegex(ValueError, "panel.data.*callers"):
                registry_commands.validate(data)

    def test_trace_defaults_binding_reads_trace_command_schema(self):
        defaults_path = self.root / registry_command_bindings.TRACE_DEFAULTS_REL
        rendered = defaults_path.read_text(encoding="utf-8")
        self.assertIn("TRACE_NODE_THRESHOLD = 0.8", rendered)
        self.assertIn("TRACE_EDGE_THRESHOLD = 0.98", rendered)

        data = registry.load_registry(self.root, "commands")
        row = next(
            r
            for r in data["commands"]
            if r["name"].startswith("trace.") and "node_threshold" in r.get("args", "")
        )
        orig_args = row["args"]
        args = json.loads(orig_args)
        del args["properties"]["node_threshold"]["default"]
        row["args"] = json.dumps(args)
        with self.assertRaisesRegex(ValueError, "node_threshold"):
            registry_command_bindings.render_trace_defaults(data)

        args = json.loads(orig_args)
        args["properties"]["edge_threshold"]["default"] = 1.5
        row["args"] = json.dumps(args)
        with self.assertRaisesRegex(ValueError, "edge_threshold"):
            registry_command_bindings.render_trace_defaults(data)

    def test_drift_in_each_output_fails(self):
        for target in registry.HANDLERS["commands"].full_targets:
            path = self.root / target.rel
            text = path.read_text(encoding="utf-8")
            path.write_text(text + "\n", encoding="utf-8")
            self.assertEqual(registry.check_registries(self.root, ["commands"]),
                             [f"{target.rel}: drifted from registry/commands.toml"])
            path.write_text(text, encoding="utf-8")


class PieceGeneratorTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        for rel in (gen_piece.PIECE_H_REL, gen_piece.SCHEMA_REL, gen_piece.LIMITS_REL,
                    gen_piece.shared_colors.SOURCE_REL):
            self._write(rel, (HERE.parent / rel).read_text(encoding="utf-8"))
        self._write_pieces_with_selection(
            """\
inline constexpr const char* kPieceBadManifest = "piece.bad_manifest"; // invalid manifest
// ---- bind groups of a composed module
inline constexpr std::uint32_t kPreludeVersion = 1; // prelude version
""",
        )
        self._write(
            gen_piece.CHECKS_CPP_REL,
            'Verdict f() { return fail(kPieceBadManifest, "bad"); }\n',
        )
        self._write(gen_piece.UI_DEFS_REL, "declare canvas: {\n    drag: (id: string) -> (),\n}\n")

    def tearDown(self):
        self.tmp.cleanup()

    def _write(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")

    def _write_pieces_with_selection(self, text: str) -> None:
        # run() needs the binding in pieces.h but reads its value from the registry.
        self._write(gen_piece.PIECES_H_REL, text + "inline constexpr std::uint32_t kMaxSelected = {};\n")

    def test_write_and_check_passes(self):
        problems, rendered = gen_piece.run(self.root, write=True)
        self.assertEqual(problems, [])
        self.assertIn("`piece.bad_manifest`", rendered)
        self.assertIn("caliper-blueprint-v4.schema.json", rendered)
        problems, _ = gen_piece.run(self.root, write=False)
        self.assertEqual(problems, [])

    def test_undocumented_check_code_fails(self):
        self._write(gen_piece.CHECKS_CPP_REL, 'Verdict f() { return fail(kPieceMystery, "bad"); }\n')
        problems, _ = gen_piece.run(self.root, write=True)
        self.assertTrue(any("kPieceMystery" in p for p in problems), problems)

    def test_commented_enumeration_leaves_a_manifest_field_without_a_type(self):
        header = (self.root / gen_piece.PIECE_H_REL).read_text(encoding="utf-8")
        self._write(gen_piece.PIECE_H_REL, header.replace("enum class", "/*\nenum class") + "*/\n")
        problems, _ = gen_piece.run(self.root, write=True)
        self.assertTrue(any("piece_input.kind" in p and gen_piece.PIECE_H_REL in p for p in problems), problems)

    def test_extra_manifest_value_leaves_the_enumeration_without_a_match(self):
        schema = json.loads((self.root / gen_piece.SCHEMA_REL).read_text(encoding="utf-8"))
        schema["$defs"]["piece_input"]["properties"]["kind"]["enum"].append("other")
        self._write(gen_piece.SCHEMA_REL, json.dumps(schema))
        problems, _ = gen_piece.run(self.root, write=True)
        self.assertTrue(any("InputKind" in p and gen_piece.SCHEMA_REL in p for p in problems), problems)

    def test_parse_pieces_h_resolves_caliper_codes_bindings(self):
        codes_h_text = """\
// caliper_codes.gen.h: canonical refusal, error, and diagnostic code constants.
#pragma once

namespace caliper_codes {

inline constexpr char kPrefixPiece[] = "piece.";
inline constexpr char kPrefixProgram[] = "program.";

inline constexpr char kPieceBadManifest[] = "piece.bad_manifest";
inline constexpr char kProgramDrawTimeout[] = "program.draw_timeout";

}  // namespace caliper_codes
"""
        pieces_h_text = """\
// Invalid manifest entry.
inline constexpr const char* kPieceBadManifest = caliper_codes::kPieceBadManifest;
inline constexpr const char* kProgramDrawTimeout = ::caliper_codes::kProgramDrawTimeout; // frame timed out
inline constexpr const char* kPieceLiteral = "piece.literal_ok"; // literal fallback
// ---- bind groups of a composed module
inline constexpr std::uint32_t kPreludeVersion = 1; // prelude version
"""
        codes_map = gen_piece.parse_codes_gen_h(codes_h_text)
        codes, bindings = gen_piece.parse_pieces_h(pieces_h_text, codes_map=codes_map)
        self.assertEqual(
            codes,
            [
                ("kPieceBadManifest", "piece.bad_manifest", "Invalid manifest entry."),
                ("kProgramDrawTimeout", "program.draw_timeout", "frame timed out"),
                ("kPieceLiteral", "piece.literal_ok", "literal fallback"),
            ],
        )
        self.assertEqual(bindings, [("kPreludeVersion", "1", "prelude version")])

        # End-to-end run() resolves caliper_codes::k* from src/caliper_codes.gen.h.
        self._write(gen_piece.CODES_H_REL, codes_h_text)
        self._write_pieces_with_selection(pieces_h_text)
        problems, rendered = gen_piece.run(self.root, write=True)
        self.assertEqual(problems, [])
        self.assertIn("| `piece.bad_manifest` | `kPieceBadManifest` | Manifest check | Invalid manifest entry. |", rendered)
        self.assertIn("| `program.draw_timeout` | `kProgramDrawTimeout` | Host runtime | frame timed out |", rendered)
        self.assertIn("| `piece.literal_ok` | `kPieceLiteral` | Composer and reflection | literal fallback |", rendered)

        # Offscreen text layout lint codes classify separately from static UI checks.
        self._write_pieces_with_selection(
            """\
inline constexpr const char* kPieceBadManifest = "piece.bad_manifest"; // invalid manifest
inline constexpr const char* kPieceUiLintEmptyPanel = "piece.ui_lint_empty_panel"; // empty panel
inline constexpr const char* kPieceUiLintTextClipped = "piece.ui_lint_text_clipped"; // clipped text
inline constexpr const char* kPieceUiLintTextOverlap = "piece.ui_lint_text_overlap"; // overlapping text
// ---- bind groups of a composed module
inline constexpr std::uint32_t kPreludeVersion = 1; // prelude version
""",
        )
        problems, rendered = gen_piece.run(self.root, write=True)
        self.assertEqual(problems, [])
        self.assertIn("| `piece.ui_lint_empty_panel` | `kPieceUiLintEmptyPanel` | UI static check | empty panel |", rendered)
        self.assertIn(
            "| `piece.ui_lint_text_clipped` | `kPieceUiLintTextClipped` | UI offscreen layout check | clipped text |",
            rendered,
        )
        self.assertIn(
            "| `piece.ui_lint_text_overlap` | `kPieceUiLintTextOverlap` | UI offscreen layout check | overlapping text |",
            rendered,
        )

        # Unresolved caliper_codes::k* constant fails cleanly in parse_pieces_h and run().
        self._write(
            gen_piece.PIECES_H_REL,
            "inline constexpr const char* kPieceBadManifest = caliper_codes::kPieceMissing;\n",
        )
        with self.assertRaisesRegex(ValueError, "caliper_codes::kPieceMissing"):
            gen_piece.parse_pieces_h(
                "inline constexpr const char* kPieceBadManifest = caliper_codes::kPieceMissing;\n",
                codes_map=codes_map,
            )
        problems, _ = gen_piece.run(self.root, write=False)
        self.assertTrue(any("caliper_codes::kPieceMissing" in p for p in problems), problems)


class PackagesGeneratorTest(unittest.TestCase):
    WHEEL_TARGETS = """
[tool.scikit-build]
build.targets = ["_desktop", "_both", "caliper-viewer"]

[[tool.scikit-build.overrides]]
if.platform-system = "^linux$"
build.targets = ["_linux", "_both"]
"""
    GLFW_SHA = "3d89365fdb7449487993515156cf81011dc6121c"
    DUCKDB_SHA = "069cc9f9b5be802405797faecc284961b07c70ef"
    TOKENS_SHA = "2ee7639ff8fb3cd0e0d7a846826f92e58e90fb99"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self._write(
            gen_pkgs.PYPROJECT_REL,
            """\
[build-system]
requires = ["scikit-build-core>=0.10", "nanobind>=2"]

[project]
name = "caliper"
version = "0.1.0"
requires-python = ">=3.12"
dependencies = ["numpy", "websockets", "Pillow"]

[project.optional-dependencies]
torch = ["torch"]
examples = ["torch", "torchvision"]
notebook = ["anywidget"]
interp = ["transformer-lens==3.9.0", "circuit-tracer @ git+https://github.com/decoderesearch/circuit-tracer.git@82996f144b3371ae858ea5713590d004c218f0c2"]
agent = ["pydantic-ai-slim[anthropic]>=2.68,<3"]
test = ["pytest>=8"]
docs = ["mkdocs==1.6.1"]

[project.scripts]
caliper-agent = "caliper.agent.cli:main"
""" + self.WHEEL_TARGETS,
        )
        self._write(
            gen_pkgs.GITMODULES_REL,
            """\
[submodule "third_party/glfw"]
\tpath = third_party/glfw
\turl = https://github.com/glfw/glfw.git

[submodule "third_party/duckdb"]
\tpath = third_party/duckdb
\turl = https://github.com/duckdb/duckdb.git
\tbranch = v1.5-variegata
""",
        )
        self._write(
            gen_pkgs.CMAKE_DEPS_REL,
            f"""\
set(CALIPER_TOMLPLUSPLUS_TAG v3.4.0)
set(CALIPER_NLOHMANN_JSON_VERSION 3.11.3)
set(CALIPER_NLOHMANN_JSON_SHA256 d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d)
set(CALIPER_DOCTEST_TAG v2.4.11)
set(STERNBILD_TOKENS_REPOSITORY https://github.com/sternbild-org/organization)
set(STERNBILD_TOKENS_TAG design-v2.1.0)
set(STERNBILD_TOKENS_COMMIT {self.TOKENS_SHA})
set(STERNBILD_TOKENS_SHA256 d5eb534ce05b51178cee3ce6028e08f768832d2e85e551a27eafcf13eb5f9ae5)

FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG ${{CALIPER_TOMLPLUSPLUS_TAG}})
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v${{CALIPER_NLOHMANN_JSON_VERSION}}/json.tar.xz
    URL_HASH SHA256=${{CALIPER_NLOHMANN_JSON_SHA256}})
FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG ${{CALIPER_DOCTEST_TAG}})
FetchContent_Declare(sternbild_tokens
    URL ${{STERNBILD_TOKENS_REPOSITORY}}/archive/${{STERNBILD_TOKENS_COMMIT}}.tar.gz
    URL_HASH SHA256=${{STERNBILD_TOKENS_SHA256}}
    SOURCE_SUBDIR packages/sternbild-tokens-c
    ${{_cache}})
set(_VK_TAG "vulkan-sdk-1.3.290.0")
FetchContent_Declare(zlib
    URL https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz)
FetchContent_Declare(curl
    URL https://github.com/curl/curl/releases/download/curl-8_11_1/curl-8.11.1.tar.gz)
FetchContent_Declare(vulkan-headers
    URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/${{_VK_TAG}}.tar.gz)

set(PYTORCH_VARIANT "cu124")
set(PYTORCH_VARIANT "cpu")
set(PYTORCH_VERSION "2.5.1")
set(PYTORCH_URL "https://download.pytorch.org/libtorch/cpu/libtorch-macos-arm64-${{PYTORCH_VERSION}}.zip")
set(PYTORCH_URL "https://download.pytorch.org/libtorch/${{PYTORCH_VARIANT}}/libtorch-win-shared-with-deps-${{PYTORCH_VERSION}}%2B${{PYTORCH_VARIANT}}.zip")
""",
        )
        self._write(
            gen_pkgs.WEB_PACKAGE_REL,
            json.dumps(
                {
                    "name": "@caliper/view",
                    "version": "0.1.0",
                    "devDependencies": {
                        "@playwright/test": "1.65.0",
                        "typescript": "7.0.2",
                    },
                }
            ),
        )
        self._write(gen_pkgs.EMSCRIPTEN_VERSION_REL, "6.0.13\n")
        self._write(
            gen_pkgs.VERSIONS_REL,
            """\
schema_version = 1

[entries.cpp_package]
title = "Caliper C++"
value = "0.1.0"
""",
        )
        self._init_git_with_uninitialized_submodules()

    def tearDown(self):
        self.tmp.cleanup()

    def _write(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")

    def _init_git_with_uninitialized_submodules(self) -> None:
        subprocess.run(["git", "-C", str(self.root), "init", "-q"], check=True)
        # Register gitlinks in the index with empty working directories, matching CI actions/checkout.
        for path, sha in (
            ("third_party/glfw", self.GLFW_SHA),
            ("third_party/duckdb", self.DUCKDB_SHA),
        ):
            (self.root / path).mkdir(parents=True, exist_ok=True)
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(self.root),
                    "update-index",
                    "--add",
                    "--cacheinfo",
                    f"160000,{sha},{path}",
                ],
                check=True,
            )

    def test_generate_on_uninitialized_submodules(self):
        problems, rendered = gen_pkgs.generate(self.root)
        self.assertEqual(problems, [])
        self.assertIn(
            "<!-- Generated at MkDocs build time by tools/docs/generate_packages_reference.py. -->",
            rendered,
        )
        self.assertIn("## Shipped Packages", rendered)
        self.assertIn("The Linux wheel includes `caliper._linux` and `caliper._both`.", rendered)
        self.assertIn("The macOS wheel includes `caliper._desktop`, `caliper._both`, and `caliper/bin/caliper-viewer`.", rendered)
        self.assertIn("Linux (`caliper._linux`, `caliper._both`), macOS (`caliper._desktop`, `caliper._both`, `caliper-viewer`)", rendered)
        self.assertIn("## External Dependencies", rendered)
        self.assertIn("`caliper[examples]` | Users", rendered)
        self.assertIn("`caliper[test]` | **Contributors only**", rendered)
        self.assertIn("`caliper[docs]` | **Contributors only**", rendered)
        self.assertIn("| Caliper App | `caliper`, `caliper-mcp`", rendered)
        self.assertIn("| Caliper JS |", rendered)
        self.assertIn(
            "| Caliper C++ | `Caliper` (`libcaliper_cpp`, `--component cpp`), `caliper-embed` (`libcaliper_embed`, `--component embed`, macOS and Windows) | `0.1.0` (`Caliper`), ABI v2 (`caliper-embed`) |",
            rendered,
        )
        self.assertIn(
            "`Caliper::Caliper`, optional `Caliper::Embed` (macOS and Windows), `caliper::embed` (`sdk/c/include/caliper/embed.h`)",
            rendered,
        )
        self.assertIn("| Caliper SDK | `caliper-sdk`", rendered)
        self.assertIn("[Caliper Py Reference](../python/caliper-lib-api.md)", rendered)
        self.assertIn("[Caliper Viewer](../python/viewer.md)", rendered)
        self.assertIn("[Caliper JS Elements](../web/browser-elements.md)", rendered)
        self.assertIn("[Caliper C++](../cpp/index.md)", rendered)
        self.assertIn("[Program Embedding](../cpp/embedding.md)", rendered)
        self.assertIn("[Caliper SDK Package](../instruments/sdk-package.md)", rendered)
        self.assertIn("`caliper_add_instrument()`", rendered)
        self.assertIn("`caliper-agent` (`caliper.agent.cli:main`)", rendered)
        self.assertIn("`python -m caliper.examples.mnist`", rendered)
        self.assertNotIn("caliper_agent", rendered)
        self.assertNotIn("examples/mnist/train.py", rendered)
        self.assertIn(f"`{self.GLFW_SHA}`", rendered)
        self.assertIn(f"`{self.DUCKDB_SHA}` (branch `v1.5-variegata`)", rendered)
        self.assertIn("`design-v2.1.0` (commit `%s`)" % self.TOKENS_SHA, rendered)
        self.assertIn("`v3.11.3` (`SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d`)", rendered)
        self.assertIn("`8.11.1` (tag `curl-8_11_1`)", rendered)
        self.assertIn("`vulkan-sdk-1.3.290.0`", rendered)
        self.assertIn("libtorch-macos-arm64-2.5.1.zip", rendered)
        self.assertIn("`@playwright/test`", rendered)
        self.assertIn("`6.0.13`", rendered)
        self.assertFalse((self.root / "docs" / gen_pkgs.PAGE_REL).exists())

    def test_cli_validates_and_prints_stdout(self):
        proc = subprocess.run(
            [sys.executable, str(HERE / "docs" / "generate_packages_reference.py"), "--root", str(self.root)],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        proc_out = subprocess.run(
            [sys.executable, str(HERE / "docs" / "generate_packages_reference.py"), "--root", str(self.root), "--stdout"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc_out.returncode, 0, proc_out.stderr)
        self.assertIn("# Packages and Dependencies", proc_out.stdout)

    def test_unresolved_cmake_pin_fails(self):
        self._write(
            gen_pkgs.CMAKE_DEPS_REL,
            """\
FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG ${MISSING_TAG_VAR})
set(PYTORCH_VERSION "2.5.1")
set(PYTORCH_URL "https://download.pytorch.org/libtorch/cpu/libtorch-macos-arm64-${PYTORCH_VERSION}.zip")
""",
        )
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("unresolved CMake variable" in p for p in problems), problems)

    def test_unparseable_url_pin_and_missing_pytorch_version_fail(self):
        self._write(
            gen_pkgs.CMAKE_DEPS_REL,
            """\
FetchContent_Declare(mystery
    URL https://example.com/download/latest.tar.gz)
""",
        )
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("cannot parse version or tag pin" in p for p in problems), problems)
        self.assertTrue(any("PYTORCH_VERSION not found" in p for p in problems), problems)

    def test_missing_submodule_commit_fails(self):
        # Create a non-git directory where no gitlink or .git exists for submodules.
        with tempfile.TemporaryDirectory() as plain_tmp:
            plain = Path(plain_tmp)
            for rel in (
                gen_pkgs.PYPROJECT_REL,
                gen_pkgs.GITMODULES_REL,
                gen_pkgs.CMAKE_DEPS_REL,
                gen_pkgs.WEB_PACKAGE_REL,
                gen_pkgs.EMSCRIPTEN_VERSION_REL,
                gen_pkgs.VERSIONS_REL,
            ):
                dst = plain / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_text((self.root / rel).read_text(encoding="utf-8"), encoding="utf-8")
            problems, _ = gen_pkgs.generate(plain)
            self.assertTrue(any("cannot resolve 40-char pinned commit" in p for p in problems), problems)

            # Fallback via local .git/HEAD works when not in a parent Git repo.
            for sub_path, sha in (
                ("third_party/glfw", self.GLFW_SHA),
                ("third_party/duckdb", self.DUCKDB_SHA),
            ):
                head_file = plain / sub_path / ".git" / "HEAD"
                head_file.parent.mkdir(parents=True, exist_ok=True)
                head_file.write_text(sha + "\n", encoding="utf-8")
            problems, rendered = gen_pkgs.generate(plain)
            self.assertEqual(problems, [])
            self.assertIn(f"`{self.GLFW_SHA}`", rendered)

    def test_invalid_emscripten_version_fails(self):
        self._write(gen_pkgs.EMSCRIPTEN_VERSION_REL, "not-a-version\n")
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("invalid Emscripten version" in p for p in problems), problems)

    def test_dynamic_cpp_package_version_from_versions_toml(self):
        self._write(
            gen_pkgs.VERSIONS_REL,
            """\
schema_version = 1

[entries.cpp_package]
title = "Caliper C++"
value = "0.2.3"
""",
        )
        problems, rendered = gen_pkgs.generate(self.root)
        self.assertEqual(problems, [])
        self.assertIn("`Caliper` CMake package (`0.2.3`, `--component cpp`)", rendered)
        self.assertIn("`0.2.3` (`Caliper`), ABI v2 (`caliper-embed`)", rendered)

        self._write(gen_pkgs.VERSIONS_REL, "schema_version = 1\n[entries]\n")
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("entries.cpp_package.value" in p for p in problems), problems)

    def test_dynamic_version_from_scikit_build_regex(self):
        self._write(
            gen_pkgs.PYPROJECT_REL,
            """\
[build-system]
requires = ["scikit-build-core>=0.10", "nanobind>=2"]

[project]
name = "caliper"
dynamic = ["version"]
requires-python = ">=3.12"
dependencies = ["numpy", "websockets", "Pillow"]

[project.optional-dependencies]
torch = ["torch"]
examples = ["torch", "torchvision"]
notebook = ["anywidget"]
interp = ["transformer-lens==3.9.0", "circuit-tracer @ git+https://github.com/decoderesearch/circuit-tracer.git@82996f144b3371ae858ea5713590d004c218f0c2"]
agent = ["pydantic-ai-slim[anthropic]>=2.68,<3"]
test = ["pytest>=8"]
docs = ["mkdocs==1.6.1"]

[project.scripts]
caliper-agent = "caliper_agent.cli:main"

[tool.scikit-build.metadata.version]
provider = "scikit_build_core.metadata.regex"
input = "sdk/python/caliper/_versions_gen.py"
regex = '^PYTHON_PACKAGE = "(?P<value>[^"]+)"$'
""" + self.WHEEL_TARGETS,
        )

        # Missing input file fails cleanly.
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("does not exist" in p for p in problems), problems)

        # Input file without a matching line fails cleanly.
        self._write("sdk/python/caliper/_versions_gen.py", "ABI_EPOCH = 4\n")
        problems, _ = gen_pkgs.generate(self.root)
        self.assertTrue(any("did not match" in p for p in problems), problems)

        # Valid input file resolves the version cleanly.
        self._write(
            "sdk/python/caliper/_versions_gen.py",
            '# Generated\nPYTHON_PACKAGE = "0.2.5"\n',
        )
        problems, rendered = gen_pkgs.generate(self.root)
        self.assertEqual(problems, [])
        self.assertIn("`caliper` `0.2.5`", rendered)


class ExamplesDocsGeneratorTest(unittest.TestCase):
    COMMIT_A = "1111111111111111111111111111111111111111"
    COMMIT_B = "2222222222222222222222222222222222222222"
    COMMIT_C = "3333333333333333333333333333333333333333"

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def _write_text(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")

    def _write_bytes(self, rel: str, payload: bytes) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(payload)

    def test_live_repo_generates_index_and_circuit_trace(self):
        repo_root = HERE.parent
        entries = registry_examples.load_examples(repo_root)
        circuit = next(entry for entry in entries if entry["slug"] == "circuit-trace")

        problems, rendered_files, binary_assets = gen_examples.generate(repo_root)
        self.assertEqual(problems, [])
        self.assertIn(gen_examples.NAV_REL, rendered_files)
        self.assertIn(gen_examples.INDEX_REL, rendered_files)
        self.assertIn("examples/circuit-trace.md", rendered_files)

        poster_key = "examples/assets/circuit-trace.jpg"
        self.assertIn(poster_key, binary_assets)
        self.assertEqual(binary_assets[poster_key], (repo_root / circuit["media"]["poster"]).resolve())
        self.assertTrue(binary_assets[poster_key].is_file())

        nav_yml = rendered_files[gen_examples.NAV_REL]
        nav_lines = nav_yml.splitlines()
        self.assertEqual(
            nav_lines[1:5],
            [
                "nav:",
                "  - index.md",
                "  - MNIST: mnist.md",
                "  - Circuit Trace: circuit-trace.md",
            ],
        )

        index_md = rendered_files[gen_examples.INDEX_REL]
        self.assertTrue(index_md.startswith("---\nkind: index\n---\n"))
        self.assertIn("# Examples", index_md)
        self.assertIn("## Example Catalog", index_md)
        self.assertIn("[Installation](../introduction/installation.md)", index_md)
        self.assertIn("[MNIST Example](../instruments/mnist-example.md)", index_md)
        self.assertNotIn("### Class Separation", index_md)
        self.assertIn("Class Separation, which projects", index_md)
        self.assertLess(
            index_md.index("[MNIST](mnist.md)"),
            index_md.index("[Circuit Trace](circuit-trace.md)"),
        )
        self.assertIn(circuit["question"], index_md)
        self.assertIn(circuit["summary"], index_md)
        expected_tree_url = f"{circuit['repository']}/tree/{circuit['commit']}"
        expected_repo_link = f"[caliper-circuit-trace@{circuit['commit'][:8]}]({expected_tree_url})"
        self.assertIn(expected_repo_link, index_md)

        page_md = rendered_files["examples/circuit-trace.md"]
        self.assertIn("# Circuit Trace", page_md)
        self.assertIn("## Research Question", page_md)
        self.assertIn("## System Requirements", page_md)
        self.assertIn("## Execution Steps", page_md)
        self.assertIn(circuit["question"], page_md)
        self.assertIn(circuit["summary"], page_md)
        self.assertIn(f"`{circuit['id']}`", page_md)
        self.assertIn(f"`{circuit['commit']}`", page_md)
        self.assertIn(f"`{circuit['caliper_min']}`", page_md)
        self.assertIn(expected_repo_link, page_md)
        self.assertIn("[Installation](../introduction/installation.md)", page_md)
        self.assertIn("![Circuit Trace](assets/circuit-trace.jpg)", page_md)
        for req in circuit["requirements"]:
            self.assertIn(f"- {req}", page_md)
        for step in circuit["run_steps"]:
            self.assertIn(step["summary"], page_md)
            indented_cmd = "\n".join(f"    {ln}" for ln in step["command"].splitlines())
            self.assertIn(indented_cmd, page_md)

        try:
            from sternbild_docs import headings as sb_headings
        except ModuleNotFoundError:
            sb_headings = None
        if sb_headings is not None:
            for rel, content in rendered_files.items():
                if not rel.endswith(".md"):
                    continue
                tmp_md = self.root / rel
                tmp_md.parent.mkdir(parents=True, exist_ok=True)
                tmp_md.write_text(content, encoding="utf-8")
                for _, _, heading_text in sb_headings.headings(tmp_md):
                    self.assertIsNone(
                        sb_headings.judge(heading_text),
                        f"{rel}: heading {heading_text!r} broke Sternbild heading rule",
                    )

    def test_fixture_preserves_order_and_handles_optional_media(self):
        self._write_bytes("site/assets/examples/zeta.jpg", b"jpg-zeta")
        self._write_bytes("site/assets/examples/zeta.mp4", b"mp4-zeta")
        self._write_bytes("site/assets/examples/zeta.calrec", b"calrec-zeta")
        self._write_bytes("site/assets/examples/retired.png", b"png-retired")
        self._write_bytes("site/assets/examples/alpha.png", b"png-alpha")
        self._write_bytes("site/assets/examples/alpha.json", b"{}")
        self._write_text(
            registry_examples.EXAMPLES_TOML_REL,
            f"""\
schema_version = 1

[entries.zeta_demo]
id = "ai.caliperapp.zeta-demo"
title = "Zeta Demo"
question = "How does Zeta behave under intervention?"
summary = "Zeta traces layer projections during live runs."
repository = "https://example.org/org/zeta-demo"
commit = "{self.COMMIT_A}"
caliper_min = "0.2.0"
requirements = ["Python 3.12", "Caliper 0.2.0 or later"]
run_steps = [
    {{ summary = "Run Zeta.", command = "zeta --show" }},
]
media = {{ poster = "site/assets/examples/zeta.jpg", video = "site/assets/examples/zeta.mp4" }}
playback = "site/assets/examples/zeta.calrec"

[entries.retired_old]
id = "ai.caliperapp.retired-old"
title = "Retired Old"
question = "Legacy question?"
summary = "Retired entry."
repository = "https://example.org/org/retired-old"
commit = "{self.COMMIT_B}"
caliper_min = "0.1.0"
status = "retired"
replaced_by = "ai.caliperapp.alpha-demo"
requirements = ["Python 3.12"]
run_steps = [
    {{ summary = "Legacy.", command = "legacy" }},
]
media = {{ poster = "site/assets/examples/retired.png", video = "" }}

[entries.alpha_demo]
id = "ai.caliperapp.alpha-demo"
title = "Alpha Demo"
question = "How does Alpha separate clusters?"
summary = "Alpha projects embeddings into 3-D."
repository = "https://example.org/org/alpha-demo"
commit = "{self.COMMIT_C}"
caliper_min = "abcdef12"
requirements = ["Python 3.12"]
run_steps = [
    {{ summary = "Clone Alpha.", command = "git clone https://example.org/org/alpha-demo.git" }},
    {{ summary = "Run Alpha.", command = "alpha --run" }},
]
media = {{ poster = "site/assets/examples/alpha.png", video = "" }}
playback = "site/assets/examples/alpha.json"
""",
        )

        problems, rendered_files, binary_assets = gen_examples.generate(self.root)
        self.assertEqual(problems, [])
        self.assertEqual(
            set(rendered_files.keys()),
            {"examples/.nav.yml", "examples/index.md", "examples/zeta-demo.md", "examples/alpha-demo.md"},
        )
        self.assertEqual(
            set(binary_assets.keys()),
            {
                "examples/assets/zeta-demo.jpg",
                "examples/assets/zeta-demo-video.mp4",
                "examples/assets/zeta-demo.calrec",
                "examples/assets/alpha-demo.png",
                "examples/assets/alpha-demo.json",
            },
        )

        nav_yml = rendered_files[gen_examples.NAV_REL]
        self.assertNotIn("retired-old", nav_yml)
        self.assertLess(nav_yml.index("MNIST: mnist.md"), nav_yml.index("Zeta Demo: zeta-demo.md"))
        self.assertLess(nav_yml.index("Zeta Demo: zeta-demo.md"), nav_yml.index("Alpha Demo: alpha-demo.md"))

        index_md = rendered_files[gen_examples.INDEX_REL]
        self.assertNotIn("Retired Old", index_md)
        self.assertLess(index_md.index("[MNIST](mnist.md)"), index_md.index("[Zeta Demo](zeta-demo.md)"))
        self.assertLess(index_md.index("[Zeta Demo](zeta-demo.md)"), index_md.index("[Alpha Demo](alpha-demo.md)"))

        zeta_md = rendered_files["examples/zeta-demo.md"]
        self.assertIn("Caliper version `0.2.0` or later", zeta_md)
        self.assertIn("![Zeta Demo](assets/zeta-demo.jpg)", zeta_md)
        self.assertIn('<video controls preload="metadata" poster="../assets/zeta-demo.jpg">', zeta_md)
        self.assertIn('<source src="../assets/zeta-demo-video.mp4">', zeta_md)
        self.assertIn("## Recorded Playback", zeta_md)
        self.assertIn("[zeta-demo.calrec](assets/zeta-demo.calrec)", zeta_md)
        self.assertIn("<caliper-replay", zeta_md)
        self.assertIn('src="../assets/zeta-demo.calrec"', zeta_md)

        alpha_md = rendered_files["examples/alpha-demo.md"]
        self.assertIn("Caliper commit `abcdef12` or later", alpha_md)
        self.assertIn("![Alpha Demo](assets/alpha-demo.png)", alpha_md)
        self.assertNotIn("<video", alpha_md)
        self.assertNotIn("<caliper-replay", alpha_md)
        self.assertIn("[alpha-demo.json](assets/alpha-demo.json)", alpha_md)

        proc = subprocess.run(
            [sys.executable, str(HERE / "docs" / "generate_examples_docs.py"), "--root", str(self.root), "--stdout"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("=== examples/zeta-demo.md ===", proc.stdout)

    def test_fixture_reports_validation_errors(self):
        # Missing registry file.
        problems, files, assets = gen_examples.generate(self.root)
        self.assertTrue(problems)
        self.assertEqual(files, {})
        self.assertEqual(assets, {})

        # Invalid TOML syntax.
        self._write_text(registry_examples.EXAMPLES_TOML_REL, "schema_version = [\n")
        problems, files, assets = gen_examples.generate(self.root)
        self.assertTrue(problems)
        self.assertEqual(files, {})
        self.assertEqual(assets, {})

        # Missing poster file on disk.
        self._write_text(
            registry_examples.EXAMPLES_TOML_REL,
            f"""\
schema_version = 1

[entries.broken_demo]
id = "ai.caliperapp.broken-demo"
title = "Broken Demo"
question = "Does missing media fail?"
summary = "Broken media test."
repository = "https://example.org/org/broken-demo"
commit = "{self.COMMIT_A}"
caliper_min = "0.1.0"
requirements = ["Python 3.12"]
run_steps = [
    {{ summary = "Run.", command = "broken" }},
]
media = {{ poster = "site/assets/examples/missing.jpg", video = "" }}
""",
        )
        problems, files, assets = gen_examples.generate(self.root)
        self.assertTrue(any("media.poster" in p for p in problems), problems)
        self.assertEqual(files, {})
        self.assertEqual(assets, {})

        proc = subprocess.run(
            [sys.executable, str(HERE / "docs" / "generate_examples_docs.py"), "--root", str(self.root)],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 1)


if __name__ == "__main__":
    unittest.main()
