"""Wire tables follow declarations in the supplied source tree."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import wire_protocol


class WireProtocolReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "sdk/c/include/caliper/live_net.h"
        self.header.parent.mkdir(parents=True)

    def test_message_ids_follow_the_extension_macros(self):
        self.header.write_text("""
typedef enum { CALIPER_NET_MSG_BASE = 3 } Message;
/* #define CALIPER_NET_MSG_OLD 0x0040u */
#define CALIPER_NET_MSG_NEW_KIND 0x00ABu
""")
        table = wire_protocol.read("messages", self.root)
        self.assertEqual(table.rows, [("0x00ab", "new_kind")])

    def test_base_messages_use_the_direction_of_each_enum_member(self):
        self.header.write_text("""
/* Direction: V viewer, P producer, H hub. */
typedef enum CaliperNetMessageType {
    CALIPER_NET_MSG_UPDATE = 0x00AB, /* P -> V/H, H -> V   data */
    CALIPER_NET_MSG_STOP   = 0x0012  /* either   reason */
} CaliperNetMessageType;
#define CALIPER_NET_MSG_OTHER 0x00CDu
""")
        table = wire_protocol.read("base-messages", self.root)
        self.assertEqual(table.rows, [
            ("0x00ab", "update", "producer to viewer or hub, hub to viewer"),
            ("0x0012", "stop", "either"),
        ])

    def test_live_colormap_ids_must_match_the_catalog(self):
        root = Path(__file__).resolve().parents[3]
        catalog = Path("tools/colors/shared_colors.json")
        (self.root / catalog).parent.mkdir(parents=True)
        (self.root / catalog).write_bytes((root / catalog).read_bytes())
        table = wire_protocol.read("live-wire-colormaps", root)
        self.header.write_text("".join(f"#define {key} {int(value) + 1}\n" for value, _, key in table.rows))
        with self.assertRaisesRegex(ValueError, "colormap"):
            wire_protocol.read("live-wire-colormaps", self.root)

    def test_limits_follow_the_current_header(self):
        for value in (1200, 1600):
            self.header.write_text(f"#define CALIPER_NET_AUDIO_MAX_FRAMES {value}u\n")
            table = wire_protocol.read("audio-limits", self.root)
            self.assertEqual(table.rows, [("CALIPER_NET_AUDIO_MAX_FRAMES", f"{value:,}")])

    def test_expression_in_place_of_a_limit_is_not_a_literal(self):
        self.header.write_text("#define CALIPER_NET_AUDIO_MAX_FRAMES 12u + 7u\n")
        with self.assertRaisesRegex(ValueError, "AUDIO_MAX_FRAMES"):
            wire_protocol.read("audio-limits", self.root)

    def test_part_tables_preserve_section_and_key_order(self):
        source = self.root / "sdk/js/protocol/messages.ts"
        source.parent.mkdir(parents=True)
        source.write_text("""
export const PART_SECTIONS: Record<ScenePart, readonly string[]> = {
  path: ['z', 'x'],
};
export const PART_KEYS: Record<ScenePart, readonly string[]> = {
  path: ['color', 'alpha'],
};
""")
        table = wire_protocol.read("scene-parts", self.root)
        self.assertEqual(table.rows, [("path", "z, x", "color, alpha")])

    def test_instance_fields_exclude_the_common_program_envelope(self):
        source = self.root / "sdk/js/protocol/messages.ts"
        source.parent.mkdir(parents=True)
        source.write_text("""
export interface ProgramMsg {
  type: 'program';
  id: string;
  piece?: { name: string; version: number };
  bind?: Record<string, string>;
}
""")
        frames = self.root / "tests/support/fixtures/wire_v3/v3_2"
        frames.mkdir(parents=True)
        (frames / "program_set_piece.json").write_text('{"meta":{"bind":{},"id":"p","piece":{"name":"line"}}}')
        (frames / "program_remove_piece.json").write_text('{"meta":{"id":"p"}}')
        self.assertEqual(wire_protocol.read("instance", self.root).rows, [("piece", "object"), ("bind", "object")])

    def test_resource_keys_keep_optional_fields_and_exclude_payload_bytes(self):
        source = self.root / "sdk/js/protocol/messages.ts"
        source.parent.mkdir(parents=True)
        source.write_text("""
export interface ResourceMsg {
  type: 'resource';
  program: string;
  data: Uint8Array;
  format?: 'a' | 'b';
}
""")
        table = wire_protocol.read("resource", self.root)
        self.assertEqual(table.rows, [("program", "string"), ("format", "string, optional")])

    def test_mesh_values_must_match_the_binary_payload(self):
        root = Path(__file__).resolve().parents[3]
        table = wire_protocol.read("mesh", root)
        for source in table.sources:
            path = self.root / source
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((root / source).read_bytes())
        mesh = self.root / "tests/support/fixtures/wire_v3/v3_2/scene_update_mesh.json"
        frame = json.loads(mesh.read_text())
        frame["sections"][-1]["values"][-1] += 1
        mesh.write_text(json.dumps(frame))
        with self.assertRaisesRegex(ValueError, "differs from"):
            wire_protocol.read("mesh", self.root)
