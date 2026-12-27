"""C++ table facts come from the public declarations of the supplied headers."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers.cpp_headers import read


class CppHeadersReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def header(self, path, text):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")

    def test_options_keep_inheritance_and_callback_types(self):
        self.header("sdk/cpp/include/caliper/embed.hpp", """
struct ViewOptions { std::function<void(int, const char*)> report; };
struct ChartOptions : ViewOptions {
    int scale = static_cast<int>(Scale::Linear); // int other = 3;
    bool visible = true;
};
""")
        table = read("fields embed", self.root)
        self.assertEqual(table.rows, [
            ("ViewOptions", "report", "std::function<void(int, const char*)>", "empty"),
            ("ChartOptions : ViewOptions", "scale", "int", "static_cast<int>(Scale::Linear)"),
            ("", "visible", "bool", "true"),
        ])

    def test_named_struct_uses_current_initializers(self):
        path = "sdk/cpp/include/caliper/torch.hpp"
        for default in ("nullptr", "current"):
            self.header(path, f"""
struct OtherOptions {{ bool other = true; }};
struct WatchOptions {{ Session* session = {default}; std::optional<int> rate; }};
""")
            self.assertEqual(read("fields torch WatchOptions", self.root).rows, [
                ("session", "Session*", default), ("rate", "std::optional<int>", "unset"),
            ])

    def test_unreadable_field_is_an_error(self):
        self.header("sdk/cpp/include/caliper/embed.hpp", "struct ViewOptions { int x, y; };")
        with self.assertRaisesRegex(ValueError, "ViewOptions"):
            read("fields embed", self.root)

    def test_methods_exclude_nested_and_private_declarations(self):
        self.header("sdk/cpp/include/caliper/torch.hpp", """
class WatchHandle {
public:
    WatchHandle() = default;
    WatchHandle& operator=(WatchHandle&&) = delete;
    ~WatchHandle() {}
    void reset() { if (ready()) { void local(); } }
    explicit operator bool() const noexcept { return true; }
private:
    bool ready() const;
};
""")
        self.assertEqual(read("methods torch WatchHandle", self.root).rows,
                         [("reset()", "void"), ("operator bool()", "bool")])

    def test_live_attachments_exclude_canvas_calls(self):
        self.header("sdk/cpp/include/caliper/embed.hpp", """
class Core {
public:
    bool attach_window(void* view);
    // ---- Live stream attachment ----
    bool attach_link(int id, const std::string& name = "") { return attach_window(nullptr); }
    void detach();
};
""")
        self.assertEqual(read("attachments embed Core", self.root).rows, [("core.attach_link(id, name)",)])

    def test_adapter_calls_exclude_detail_functions(self):
        self.header("sdk/instrument/include/caliper/adapters/torch.hpp", """
namespace caliper::adapters {
namespace detail { inline int convert(int i); }
inline std::optional<CaliperTensor> adapt(const at::Tensor& t,
                                          uint32_t caps) { return {}; }
}
""")
        self.assertEqual(read("entry_points torch", self.root).rows, [("adapt(t, caps)",)])

    def test_pool_variants_must_agree_on_instance_calls(self):
        def variant(name, parameter):
            self.header(f"sdk/instrument/platform/pool_{name}.hpp", f"""
class ExportablePool {{
public:
    class Scope {{ public: void release(); }};
    explicit ExportablePool(int {parameter}) {{}}
    Scope use() {{ return Scope{{}}; }}
}};
""")
        variant("first", "device")
        variant("second", "/*device*/")
        name = "members pool ExportablePool"
        self.assertEqual(read(name, self.root).rows, [("ExportablePool(device)",), ("use()",)])
        variant("second", "index")
        with self.assertRaisesRegex(ValueError, "pool_second.hpp"):
            read(name, self.root)
