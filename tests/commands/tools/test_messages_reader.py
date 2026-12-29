"""Check wire values against isolated declarations of the Caliper Net header."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import messages


class MessagesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "sdk/c/include/caliper/live_net.h"
        self.header.parent.mkdir(parents=True)

    def test_keys_exclude_the_message_id_and_method_locals(self):
        module = self.root / messages.PYTHON
        module.parent.mkdir(parents=True)
        module.write_text("""
class Event:
    TYPE: ClassVar[int]
    view: str
    type: str
    def send(self):
        local: int
""")
        self.assertEqual(messages.read("keys Event", self.root).rows, [("view",), ("type",)])

    def test_series_includes_sections_and_later_fields_in_order(self):
        module = self.root / messages.PYTHON
        module.parent.mkdir(parents=True)
        module.write_text("""
class Series:
    sub: int
    values: bytes
    stamps: bytes
    cursor: int
""")
        self.assertEqual(messages.read("keys Series", self.root).rows,
                         [("sub",), ("values",), ("stamps",), ("cursor",)])

    def test_control_reply_and_selection_include_all_fields(self):
        module = self.root / messages.CONTROLS
        module.parent.mkdir(parents=True)
        module.write_text("""
class ControlReply:
    status: str
    result: dict
class Selection:
    space: str
    items: list
""")
        self.assertEqual(messages.read("keys ControlReply", self.root).rows, [("status",), ("result",)])
        self.assertEqual(messages.read("keys Selection", self.root).rows, [("space",), ("items",)])

    def test_echoes_share_the_ping_fields(self):
        module = self.root / messages.PYTHON
        module.parent.mkdir(parents=True)
        module.write_text("class Ping: nonce: int\nclass Pong(Ping): TYPE: ClassVar[int]\n")
        self.assertEqual(messages.read("keys Ping", self.root).rows, [("nonce",)])
        module.write_text("class Ping: nonce: int\nclass Pong(Ping): extra: int\n")
        with self.assertRaisesRegex(ValueError, "Pong"):
            messages.read("keys Ping", self.root)

    def test_run_and_session_states_use_distinct_groups_of_wire_strings(self):
        self.header.write_text("""
#define CALIPER_NET_RUN_LIVE "open"
#define CALIPER_NET_CAP_SESSION_ENDS "ends"
#define CALIPER_NET_RUN_NONE "idle"
#define CALIPER_NET_RUN_WAIT "pending"
""")
        self.assertEqual(messages.read("connections", self.root).rows, [("open",)])
        self.assertEqual(messages.read("states", self.root).rows, [("idle",), ("pending",)])

    def test_kind_ids_follow_the_enum_and_extension_declarations(self):
        self.header.write_text("""
typedef enum CaliperNetKind {
    CALIPER_NET_KIND_IMAGE = 11, /* data */
    CALIPER_NET_KIND_SERIES = 7
} CaliperNetKind;
#define CALIPER_NET_KIND_AUDIO 23u
""")
        self.assertEqual(messages.read("kinds", self.root).rows, [("Image", "11"), ("Series", "7")])
        self.assertEqual(messages.read("extensions", self.root).rows, [("Audio", "23")])

    def test_message_ids_use_the_base_enum_without_extensions_or_comments(self):
        self.header.write_text("""
typedef enum CaliperNetMessageType {
    CALIPER_NET_MSG_SNAPSHOT = 48, /* CALIPER_NET_MSG_OLD = 0 */
    CALIPER_NET_MSG_HELLO = 0x0001
} CaliperNetMessageType;
#define CALIPER_NET_MSG_TEXT 0x0074u
""")
        self.assertEqual(messages.read("types", self.root).rows,
                         [("0x0030", "snapshot"), ("0x0001", "hello")])

    def test_detail_limits_follow_the_quantities_in_the_table(self):
        self.header.write_text("""
#define CALIPER_NET_DETAIL_TEXT_MAX 80u
#define CALIPER_NET_MAX_DETAIL_FIELDS 3u
#define CALIPER_NET_MAX_DETAIL_ITEMS 8u
""")
        self.assertEqual(messages.read("detail-limits", self.root).rows, [
            ("CALIPER_NET_MAX_DETAIL_ITEMS", "8"),
            ("CALIPER_NET_MAX_DETAIL_FIELDS", "3"),
            ("CALIPER_NET_DETAIL_TEXT_MAX", "80"),
        ])
        self.header.write_text("#define CALIPER_NET_MAX_DETAIL_ITEMS 8u\n")
        with self.assertRaisesRegex(ValueError, "MAX_DETAIL_FIELDS"):
            messages.read("detail-limits", self.root)

    def test_flag_values_must_be_literals_on_each_read(self):
        self.header.write_text("#define CALIPER_NET_SNAP_RAW 0x10u\n")
        self.assertEqual(messages.read("flags", self.root).rows, [("CALIPER_NET_SNAP_RAW", "16")])
        self.header.write_text("#define CALIPER_NET_SNAP_RAW mask()\n")
        with self.assertRaisesRegex(ValueError, "SNAP_RAW"):
            messages.read("flags", self.root)

    def test_budget_needs_both_a_default_and_a_limit_for_each_quantity(self):
        self.header.write_text("""
#define CALIPER_NET_DEFAULT_MAX_POINTS 3000u
#define CALIPER_NET_LIMIT_MAX_POINTS 5000u
""")
        self.assertEqual(messages.read("budgets", self.root).rows, [("3,000", "5,000")])
        self.header.write_text("#define CALIPER_NET_LIMIT_MAX_POINTS 5000u\n")
        with self.assertRaisesRegex(ValueError, "MAX_POINTS"):
            messages.read("budgets", self.root)
