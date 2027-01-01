"""C++ table facts come from the public declarations of the supplied headers."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import interfaces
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

    def test_core_options_cover_the_c_descriptor_inputs(self):
        root = Path(__file__).resolve().parents[3]
        header = interfaces.C.parse_header(str(root / "sdk/c/include/caliper/embed.h"))
        desc = next(item for item in header.of("struct") if item.name == "CaliperCoreDesc")
        fields = {name for member in desc.members for name in member.names}

        # Core::try_create installs C callbacks for the two C++ functions.
        callbacks = {"on_log": "log_fn", "on_crash": "crash_fn"}
        options = set()
        current = ""
        for owner, name, _, _ in read("fields embed", root).rows:
            if owner:
                current = owner
            if current == "CoreOptions":
                options.add(callbacks.get(name, name))
        # The wrapper supplies the descriptor size and the callback state pointer.
        self.assertEqual(options, fields - {"struct_size", "userdata"})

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

    def test_attachments_include_each_public_attach_call(self):
        self.header("sdk/cpp/include/caliper/embed.hpp", """
class Core {
public:
    bool attach_window(void* window);
    void resize(int width);
    bool attach_pid(int process, const std::string& root = "") { return true; }
    bool attach(const Session& session);
    bool attach_offscreen(int width);
private:
    bool attach_live(int descriptor);
};
""")
        self.assertEqual(read("attachments embed Core", self.root).rows,
                         [("core.attach_window(window)",), ("core.attach_pid(process, root)",),
                          ("core.attach(session)",), ("core.attach_offscreen(width)",)])

    def test_adapter_calls_exclude_detail_functions(self):
        self.header("sdk/instrument/include/caliper/adapters/torch.hpp", """
namespace caliper::adapters {
namespace detail { inline int convert(int i); }
inline std::optional<CaliperTensor> adapt(const at::Tensor& t,
                                          uint32_t caps) { return {}; }
}
""")
        self.assertEqual(read("entry_points torch", self.root).rows, [("adapt(t, caps)",)])
