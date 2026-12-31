"""Exercise the declaration order and references in the example tables."""

import json
import shutil
import struct
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import blueprint_instances, wire_frames


class BlueprintInstancesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.demo = self.root / "examples/demo"
        module = self.root / wire_frames.PYTHON
        module.parent.mkdir(parents=True)
        shutil.copyfile(Path(__file__).resolve().parents[3] / wire_frames.PYTHON, module)

    def blueprint(self, name, text):
        folder = self.demo / "instruments" / name
        folder.mkdir(parents=True)
        (folder / f"{name}.blueprint.toml").write_text(text, encoding="utf-8")

    def test_panel_order_and_pins_follow_the_panel_references(self):
        schema = self.root / blueprint_instances.SCHEMA_REL
        schema.parent.mkdir(parents=True)
        schema.write_text(json.dumps({"$defs": {
            "panel": {"oneOf": [{"$ref": "#/$defs/plot"}]},
            "plot": {"required": ["kind"], "properties": {"kind": {"const": "ui"}}},
        }}), encoding="utf-8")
        self.blueprint("plot", """
panel = [{id = "top", kind = "ui"}, {id = "bottom", kind = "ui"}]
control = [{id = "pause", kind = "button", bind = "run:pause"}]
[[program]]
panel = "bottom"
piece = {name = "trace", version = 2}
[[program]]
panel = "top"
piece = {name = "axes", version = 1}
""")
        table = blueprint_instances.read("demo panels-and-controls plot", self.root)
        self.assertEqual(table.rows, [("top", "axes@1 (ui)"), ("bottom", "trace@2 (ui)"),
                                      ("pause", "button (run:pause)")])
        panels = blueprint_instances.read("demo panels plot", self.root)
        self.assertEqual(panels.rows, table.rows[:-1])

    def test_instrument_programs_keep_inline_ids_and_piece_versions_in_order(self):
        self.blueprint("chart", """
instrument.title = "Chart"
program = [{id = "samples"}, {piece = {name = "line", version = 3}}]
""")
        table = blueprint_instances.read("demo programs chart", self.root)
        self.assertEqual(table.rows, [("Chart", "samples, line@3")])

    def test_replay_uses_the_latest_declared_catalog(self):
        header = self.root / wire_frames.HEADER
        header.parent.mkdir(parents=True)
        shutil.copyfile(Path(__file__).resolve().parents[3] / wire_frames.HEADER, header)

        def catalog(*names):
            data = json.dumps({"views": [{"name": name} for name in names]}).encode()
            frame = struct.Struct("<4sHHHHIIHH")
            return frame.pack(b"CALW", 3, 2, 0x0020, 0, frame.size + len(data), len(data), 0, 0) + data

        recording = self.demo / "recording/recording.calrec"
        recording.parent.mkdir(parents=True)
        recording.write_bytes(catalog("old") + catalog("value", "index"))
        table = blueprint_instances.read("demo replay", self.root)
        self.assertEqual(table.rows, [("value",), ("index",)])

    def replay_header(self, text):
        header = self.root / wire_frames.HEADER
        header.parent.mkdir(parents=True)
        header.write_text(text, encoding="utf-8")
        recording = self.demo / "recording/recording.calrec"
        recording.parent.mkdir(parents=True)
        shutil.copyfile(Path(__file__).resolve().parents[3] / wire_frames.FIXTURES / "views.bin", recording)

    def test_replay_reads_a_final_catalog_id_without_a_comma(self):
        text = (Path(__file__).resolve().parents[3] / wire_frames.HEADER).read_text(encoding="utf-8")
        # The catalog frame in views.bin has type 0x0020.
        views = next(line for line in text.splitlines() if "= 0x0020," in line)
        end = "} CaliperNetMessageType;"
        last = views.partition(",")[0]
        self.replay_header(text.replace(views, "").replace(end, f",\n{last}\n{end}"))
        table = blueprint_instances.read("demo replay", self.root)
        self.assertEqual(table.rows, [("attn",), ("embedding",), ("loss",)])

    def test_replay_rejects_a_different_selection_id(self):
        text = (Path(__file__).resolve().parents[3] / wire_frames.HEADER).read_text(encoding="utf-8")
        self.replay_header(text.replace("0x0060", "0x0061"))
        with self.assertRaisesRegex(ValueError, "SELECTION"):
            blueprint_instances.read("demo replay", self.root)
