"""Check UI table data with small Luau and C++ declarations."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.generate_piece_reference import UI_DEFS_REL, UI_VM_REL
from tools.docs.readers import ui_luau


class UiLuauReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.defs = self.root / UI_DEFS_REL
        self.defs.parent.mkdir(parents=True)
        (self.root / UI_VM_REL).write_text('constexpr std::string_view kUiColormapNames[] = {"blue"};')

    def test_step_limit_comes_from_the_file_constant(self):
        source = self.defs.with_name("ui_frame_guard.cpp")
        declaration = "constexpr std::uint64_t synchronous_limit = 12345;"
        source.write_text(f"namespace {{\n{declaration}\n}}\n")
        self.assertEqual(ui_luau.read("step-limit", self.root).rows, [("synchronous_limit", "12,345")])
        source.write_text(f"""namespace {{
// {declaration}
const char* example = "{declaration}";
void step() {{ {declaration} }}
}}
""")
        with self.assertRaisesRegex(ValueError, "synchronous_limit"):
            ui_luau.read("step-limit", self.root)

    def test_calls_keep_callback_arguments_and_each_overload(self):
        self.defs.write_text("""
declare panel: {
    draw: ((fn: () -> ()) -> ())
        & ((tag: string | number, fn: () -> ()) -> (number, boolean)),
}
""")
        self.assertEqual(ui_luau.read("calls panel", self.root).rows, [
            ("panel", "panel.draw(fn) or panel.draw(tag, fn) -> (number, boolean)"),
        ])

    def test_area_defaults_follow_the_header_by_field_name(self):
        self.defs.write_text("export type AreaOpts = {\n    order: number?,\n    bg: number?,\n}\n")
        header = self.defs.with_name("ui_backend.h")
        header.write_text("struct UiAreaOptions { std::optional<unsigned> bg; double order = 2.0; };")
        self.assertEqual(ui_luau.read("area", self.root).rows,
                         [("order", "number?", "2"), ("bg", "number?", "nil")])
        header.write_text("struct UiAreaOptions { double order = 2.0; };")
        with self.assertRaisesRegex(ValueError, "bg"):
            ui_luau.read("area", self.root)

    def test_function_range_follows_the_declaration_order(self):
        self.defs.write_text("""
declare events: {
    count: () -> number,
    get: (key: string?) -> Hit?,
    clear: () -> (),
}
""")
        self.assertEqual(ui_luau.read("functions events.get..clear", self.root).rows, [
            ("events.get", "events.get(key?) -> Hit?"),
            ("events.clear", "events.clear()"),
        ])
        with self.assertRaises(ValueError):
            ui_luau.read("functions events.clear..get", self.root)

    def test_types_keep_aliases_and_intersections_apart_from_module_records(self):
        self.defs.write_text("""
export type Key = number | string
export type Entry = Base & {
    read key: Key?,
}
export type ListModule = {
    read first: () -> Entry?,
}
declare list: ListModule
""")
        self.assertEqual(ui_luau.read("types", self.root).rows,
                         [("Key", "number | string"), ("Entry", "Base & { read key: Key? }")])
        self.assertEqual(ui_luau.read("furniture", self.root).rows, [("list", "list.first() -> Entry?")])

    def test_views_take_the_tensor_overload_and_the_source_record(self):
        self.defs.write_text("""
export type Batch = {
    read xs: { number }?,
    read ys: { number }?,
    read source: string?,
}
declare draw: {
    image: ((source: string | TensorData) -> Input)
        & ((values: { number }, width: number) -> Input),
    dots: (id: string, opts: Batch) -> (),
    curve: (label: string, source: string) -> (),
}
""")
        self.assertEqual(ui_luau.read("views", self.root).rows, [
            ("draw.image", "draw.image(source) -> Input"),
            ("draw.dots", "draw.dots(id, opts: Batch)"),
        ])
