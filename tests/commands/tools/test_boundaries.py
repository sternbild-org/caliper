"""Run each published checker on independent, temporary source trees."""

from collections import Counter
from contextlib import chdir
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.boundaries.check import base_findings, compare, git
from tools.boundaries.includes import check as includes
from tools.boundaries.platform import check as platform
from tools.boundaries.python import check as python_imports
from tools.boundaries.web import check as web_imports


class SourceCases:
    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.write(self.source, self.good)
        for path, text in self.support.items():
            self.write(path, text)

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text)

    def findings(self):
        return Counter(self.tool.scan(self.root))

    def test_wrong_dependency_fails(self):
        self.write(self.source, self.bad)
        self.assertIn(self.source, {path for path, detail in self.findings()})


class BoundaryCases(SourceCases):

    def test_listed_dependency_passes(self):
        self.write(self.source, self.bad)
        findings = self.findings()
        self.assertEqual(list(compare(findings, [self.source], findings)), [])

    def test_second_dependency_in_listed_file_fails(self):
        self.write(self.source, self.bad)
        previous = self.findings()
        self.write(self.source, self.bad + self.other)
        self.assertIn("grew", next(compare(self.findings(), [self.source], previous)))

    def test_stale_entry_fails(self):
        self.assertIn("stale", next(compare(self.findings(), [self.source], Counter())))

    def test_split_can_transfer_violations_to_new_paths(self):
        self.write(self.source, self.bad + self.other)
        previous = self.findings()
        self.write(self.source, self.good)
        paths = [self.source + suffix for suffix in (".a.cpp", ".b.cpp")]
        self.write(paths[0], self.bad)
        self.write(paths[1], self.other)
        self.assertEqual(list(compare(self.findings(), paths, previous)), [])

    def test_transfer_requires_the_new_path(self):
        self.write(self.source, self.bad)
        findings = self.findings()
        self.assertIn("missing", next(compare(findings, [], findings)))


class Includes(BoundaryCases, unittest.TestCase):
    tool = includes
    source = "src/compute/tests/probe.cpp"
    good = '#include "protocol/base.h"\n'
    bad = '#include "app/window.h"\n'
    other = "#include <core/commands.h>\n"
    support = {}

    def test_public_header_cannot_use_a_layer(self):
        self.write("sdk/cpp/include/caliper/probe.hpp", self.good)
        self.assertIn(("sdk/cpp/include/caliper/probe.hpp", "protocol/base.h"), self.findings())

    def test_relative_include_cannot_bypass_a_layer(self):
        self.write(self.source, '#include "../../app/window.h"\n')
        self.assertIn((self.source, "app/window.h"), self.findings())

    def test_app_can_use_the_public_interface_of_agent(self):
        self.write("src/app/probe.cpp", '#include "agent/mcp/server.h"\n')
        self.assertFalse(self.findings())

    def test_app_cannot_use_private_headers_from_agent(self):
        self.write("src/app/probe.cpp", '#include "agent/mcp/codec.h"\n')
        self.assertIn(("src/app/probe.cpp", "agent/mcp/codec.h"), self.findings())


class PythonImports(SourceCases, unittest.TestCase):
    tool = python_imports
    source = "sdk/python/caliper/base.py"
    good = "import caliper\n"
    bad = "from .interp import helper\n"
    other = "import caliper.agent\n"
    support = {
        "sdk/python/caliper/__init__.py": "",
        "sdk/python/caliper/agent/__init__.py": "",
        "sdk/python/caliper/interp/__init__.py": "",
        "sdk/python/caliper/interp/helper.py": "from .. import base\n",
    }

    def test_initializer_cannot_import_agent_modules(self):
        self.write("sdk/python/caliper/__init__.py", self.other)
        self.assertIn(("sdk/python/caliper/__init__.py", "caliper.agent"), self.findings())

    def test_interpretation_can_use_the_base(self):
        self.assertFalse(self.findings())

    def test_initializer_cannot_import_interpretation_modules(self):
        self.write("sdk/python/caliper/__init__.py", self.bad)
        self.assertIn(("sdk/python/caliper/__init__.py", "caliper.interp.helper"), self.findings())


class WebImports(SourceCases, unittest.TestCase):
    tool = web_imports
    source = "sdk/js/client/probe.ts"
    good = "import '../protocol/message.js';\n"
    bad = "import '../../../web/src/audio/player.js';\n"
    support = {
        "web/src/audio/player.ts": "export {};",
        "web/src/page/viewer.ts": "import '../../../sdk/js/client/probe.js';",
        "sdk/js/protocol/message.ts": "export {};",
    }

    def test_viewer_can_use_the_client(self):
        self.assertFalse(self.findings())

    def test_type_import_in_a_new_folder_cannot_reach_the_viewer(self):
        source = "sdk/js/views/probe.ts"
        self.write(source, "import type { Page } from '../../../web/src/page/viewer.js';")
        self.assertIn(source, {path for path, detail in self.findings()})

    def test_syntax_error_is_never_a_baseline_entry(self):
        self.write(self.source, "const broken: = ;")
        with self.assertRaisesRegex(ValueError, "Parsing error"):
            self.findings()


class PlatformConditions(BoundaryCases, unittest.TestCase):
    tool = platform
    source = "src/core/session/probe.cpp"
    good = "#if defined(__clang__)\n#endif\n"
    bad = "#ifdef _WIN32\n#endif\n"
    other = "#if CALIPER_HAVE_VULKAN\n#endif\n"
    support = {}

    def test_git_base_uses_only_listed_occurrences_from_the_archive(self):
        baseline = Path("tools/boundaries/platform/baseline.txt")
        self.write(baseline, self.source + "\n")
        self.write(self.source, self.bad + self.bad)
        for folder in self.tool.FOLDERS:
            self.write(f"{folder}/other.cpp", self.other)
        with chdir(self.root):
            git("init", "-q")
            git("add", ".")
            base = git("write-tree").decode().strip()
            self.write(self.source, self.good)
            self.write(baseline, "")
            previous = base_findings(self.tool, baseline, base)
        self.assertEqual(previous, Counter({(self.source, "ifdef _WIN32"): 2}))

    def test_only_implementation_paths_are_exempt(self):
        for path in ("src/core/platform/mac.mm", "src/app/platform/win.cpp",
                     "src/compute/device/metal/memory.mm", "src/compute/device/host/probe.cpp",
                     "src/compute/device/new/kernels/probe.cpp",
                     "src/compute/device/cuda/kernel.cu", "src/compute/gfx/webgpu_backend.cpp"):
            self.write(path, self.bad)
        self.assertFalse(self.findings())

    def test_device_registry_is_shared(self):
        self.write("src/compute/device/registry.cpp", self.other)
        self.assertIn(("src/compute/device/registry.cpp", "if CALIPER_HAVE_VULKAN"), self.findings())

    def test_continuation_in_an_elif_counts_once(self):
        self.write(self.source, "#if X\n# elif X || \\\n defined(__linux__) || defined(__APPLE__)\n#endif\n")
        self.assertEqual(self.findings().total(), 1)

    def test_text_outside_a_condition_is_ignored(self):
        self.write(self.source, '/*\n#ifdef _WIN32\n*/\nR"cpp(\n#if CUDA\n)cpp"\n#if X // __APPLE__\n#endif')
        self.assertFalse(self.findings())

    def test_cuda_header_probe_in_a_test_counts(self):
        self.write("tests/commands/probe.cuh", "#if __has_include(<cuda_runtime_api.h>)\n#endif")
        self.assertEqual(self.findings().total(), 1)
