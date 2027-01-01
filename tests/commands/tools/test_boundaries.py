"""Run each published checker on independent, temporary source trees."""

from collections import Counter, defaultdict
from importlib.util import spec_from_file_location
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import ModuleType
import unittest
from unittest.mock import patch

from tools.boundaries import git_base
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


class PlatformConditions(SourceCases, unittest.TestCase):
    tool = platform
    source = "src/core/session/probe.cpp"
    good = "#if defined(__clang__)\n#endif\n"
    bad = "#ifdef _WIN32\n#endif\n"
    other = "#if CALIPER_HAVE_VULKAN\n#endif\n"
    support = {}

    def test_only_implementation_paths_are_exempt(self):
        for path in ("src/core/platform/mac.mm", "src/app/platform/win.cpp",
                     "src/compute/device/metal/memory.mm", "src/compute/device/host/probe.cpp",
                     "src/compute/device/cuda/kernel.cu", "src/compute/gfx/webgpu_backend.cpp"):
            self.write(path, self.bad)
        self.assertFalse(self.findings())

    def test_device_registry_is_shared(self):
        self.write("src/compute/device/registry.cpp", self.other)
        self.assertIn(("src/compute/device/registry.cpp", "#if CALIPER_HAVE_VULKAN"), self.findings())

    def test_continuation_in_an_elif_counts_once(self):
        self.write(self.source, "#if X\n# elif X || \\\n defined(__linux__) || defined(__APPLE__)\n#endif\n")
        self.assertEqual(self.findings().total(), 1)

    def test_text_outside_a_condition_is_ignored(self):
        self.write(self.source, '/*\n#ifdef _WIN32\n*/\nR"cpp(\n#if CUDA\n)cpp"\n#if X // __APPLE__\n#endif')
        self.assertFalse(self.findings())

    def test_cuda_header_probe_in_a_test_counts(self):
        self.write("tests/commands/probe.cuh", "#if __has_include(<cuda_runtime_api.h>)\n#endif")
        self.assertEqual(self.findings().total(), 1)


    def test_python_os_name_in_shared_code_counts(self):
        self.write("sdk/python/caliper/probe.py", 'import sys\nfrom os import name\nif sys.platform == "darwin":\n    pass\n')
        self.assertEqual(self.findings(), Counter([
            ("sdk/python/caliper/probe.py", "sys.platform"), ("sdk/python/caliper/probe.py", "os.name")]))

    def test_python_platform_packages_are_exempt(self):
        for path in ("sdk/python/caliper/_platform/system_mac.py", "src/agent/sidecar/platform/keys_win.py",
                     "tests/acceptance/platforms/desktop.py", "tools/shaders/shader_platform/__init__.py"):
            self.write(path, 'import os\nPOSIX = os.name == "posix"\n')
        self.assertFalse(self.findings())

    def test_python_tests_and_tools_count(self):
        for path in ("sdk/python/tests/test_probe.py", "tools/package/package_mac.py"):
            self.write(path, 'import platform\nMAC = platform.system() == "Darwin"\n')
        self.assertEqual(self.findings(), Counter([
            ("sdk/python/tests/test_probe.py", "platform.system"), ("tools/package/package_mac.py", "platform.system")]))

    def test_python_text_outside_code_is_ignored(self):
        self.write("sdk/python/caliper/probe.py", '"""Read sys.platform in the platform package."""\n# os.name\nTEXT = "platform.system"\n')
        self.assertFalse(self.findings())


class BaseComparison(unittest.TestCase):
    """Compare a working tree with the commit that a branch started from.

    The test design check and the retired word check compare their counts in
    this way. The cases count platform conditions as their detail.
    """

    windows = "#ifdef _WIN32\n#endif\n"
    linux = "#ifdef __linux__\n#endif\n"

    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.git("init", "-q", "-b", "main")
        self.write("src/core/a.cpp", self.windows * 2)
        self.write("src/core/b.cpp", self.linux)
        self.commit()
        self.git("update-ref", "refs/remotes/origin/main", "HEAD")

    def git(self, *args):
        # The settings of the machine must not reach the fixture, and a commit needs a name.
        subprocess.run(["git", "-C", str(self.root), "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                        "-c", "commit.gpgsign=false", *args], check=True, capture_output=True)

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "Case")

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text)

    @staticmethod
    def count(texts):
        files = defaultdict(Counter)
        for path, text in texts:
            for condition in platform.conditions(text):
                files[condition][path] += 1
        return files

    def errors(self, base=None):
        commit = git_base.resolve(self.root, base, "The check")
        now = self.count(git_base.tree_texts(self.root, platform.shared))
        then = self.count(git_base.base_texts(self.root, commit, platform.shared))
        return [f"#{detail}: {current} uses, {old} at the base. More uses in: {', '.join(paths)}"
                for detail, current, old, paths in git_base.growth(now, then)]

    def test_move_and_split_pass_with_no_other_edit(self):
        (self.root / "src/core/a.cpp").unlink()
        self.write("src/runtime/first.cpp", self.windows)
        self.write("src/runtime/second.cpp", self.windows)
        self.assertEqual(self.errors(), [])

    def test_copy_fails(self):
        self.write("src/runtime/copy.cpp", self.windows)
        self.assertEqual(self.errors(), [
            "#ifdef _WIN32: 3 uses, 2 at the base. More uses in: src/runtime/copy.cpp"])

    def test_removed_condition_does_not_pay_for_a_new_one(self):
        self.write("src/core/a.cpp", self.windows)
        self.write("src/core/b.cpp", self.linux + "#if CALIPER_HAVE_VULKAN\n#endif\n")
        self.assertEqual(self.errors(), [
            "#if CALIPER_HAVE_VULKAN: 1 uses, 0 at the base. More uses in: src/core/b.cpp"])

    def test_default_base_shows_a_committed_condition(self):
        self.write("src/core/b.cpp", self.linux * 2)
        self.commit()
        self.assertEqual(len(self.errors()), 1)
        self.assertEqual(self.errors("HEAD"), [])

    def test_missing_base_tells_how_to_fetch_it(self):
        missing = "0123456789abcdef0123456789abcdef01234567"
        with self.assertRaisesRegex(ValueError, f"Run `git fetch origin {missing}`"):
            self.errors(missing)
        self.git("update-ref", "-d", "refs/remotes/origin/main")
        with self.assertRaisesRegex(ValueError, "Run `git fetch origin main`"):
            self.errors()


class Includes(SourceCases, unittest.TestCase):
    tool = includes
    source = "src/compute/tests/probe.cpp"
    good = '#include "protocol/base.h"\n'
    bad = '#include "app/window.h"\n'
    support = {}

    def test_public_header_cannot_use_a_layer(self):
        self.write("sdk/cpp/include/caliper/probe.hpp", self.good)
        self.assertIn(("sdk/cpp/include/caliper/probe.hpp", "protocol/base.h"), self.findings())

    def test_relative_include_cannot_bypass_a_layer(self):
        self.write(self.source, '#include "../../app/window.h"\n')
        self.assertIn((self.source, "app/window.h"), self.findings())

    def test_app_cannot_use_private_headers_from_agent(self):
        self.write("src/app/probe.cpp", '#include "agent/mcp/codec.h"\n#include "agent/acp/acp_client.h"\n')
        self.assertEqual(self.findings(), Counter([("src/app/probe.cpp", "agent/mcp/codec.h")]))

    def test_shell_cannot_include_its_clients(self):
        source = "src/app/shell/probe.cpp"
        self.write(source, '#include "app/api/app_api.h"\n'
                           '#include "app/builder/app_session.h"\n'
                           '#include "app/pages/instrument_page.h"\n')
        self.assertEqual(self.findings(), Counter([
            (source, "app/api/app_api.h"),
            (source, "app/builder/app_session.h"),
            (source, "app/pages/instrument_page.h"),
        ]))

    def test_include_directory_cannot_hide_a_folder(self):
        self.write("tools/shaders/library/include/caliper/library.h", "")
        self.write(self.source, '#include "caliper/library.h"\n#include <caliper/library.h>\n')
        self.assertEqual(self.findings(), Counter({
            (self.source, "tools/shaders/library/include/caliper/library.h"): 2}))

    def test_bare_name_cannot_hide_a_module(self):
        self.write("src/agent/mcp/tests/helper.h", "")
        self.write("src/app/probe.cpp", '#include "helper.h"\n')
        self.assertEqual(self.findings(), Counter([("src/app/probe.cpp", "agent/mcp/tests/helper.h")]))

    def test_header_beside_the_file_is_the_one_included(self):
        self.write("src/agent/mcp/tests/helper.h", "")
        self.write("src/app/helper.h", "")
        self.write("src/app/probe.cpp", '#include "helper.h"\n')
        self.assertFalse(self.findings())

    def test_name_with_two_files_meets_the_rule_of_each(self):
        self.write("src/agent/mcp/tests/shared/helper.h", "")
        self.write("src/runtime/loading/shared/helper.h", "")
        self.write("src/app/probe.cpp", '#include "shared/helper.h"\n')
        self.assertEqual(self.findings(), Counter([("src/app/probe.cpp", "agent/mcp/tests/shared/helper.h")]))

    def test_bare_name_in_angle_brackets_is_a_system_header(self):
        self.write("src/agent/mcp/platform/stdio.h", "")
        self.write("src/app/probe.cpp", "#include <stdio.h>\n")
        self.assertFalse(self.findings())

    def test_module_tests_inherit_layer_and_module_rules(self):
        source = "src/runtime/loading/tests/probe.cpp"
        self.write(source, '#include "runtime/interface_engine/ui_imgui.h"\n'
                           '#include "runtime/blueprint_runtime/blueprint_runtime.h"\n'
                           '#include "app/pages/landing_screen.h"\n')
        self.write("src/runtime/interface_engine/probe.cpp", '#include "runtime/loading/load_frame.h"\n')
        self.assertEqual(self.findings(), Counter([
            (source, "runtime/interface_engine/ui_imgui.h"),
            (source, "runtime/blueprint_runtime/blueprint_runtime.h"),
            (source, "app/pages/landing_screen.h"),
        ]))

    def test_product_code_uses_no_tests_and_no_examples(self):
        support, rule = "tests/support/probe.h", "examples/mnist/probe.hpp"
        self.write(support, "")
        self.write(rule, "")
        product = "src/core/session/probe.cpp"
        # A path from the root, a relative path and a path from an include folder of the target.
        self.write(product, f'#include "{support}"\n#include "../../../{rule}"\n#include "support/probe.h"\n')
        module_test = "sdk/cpp/tests/probe.cpp"
        self.write(module_test, '#include "support/probe.h"\n#include "mnist/probe.hpp"\n')
        self.write("examples/mnist/train.cpp", '#include "probe.hpp"\n')
        self.assertEqual(self.findings(), Counter({(product, support): 2, (product, rule): 1, (module_test, rule): 1}))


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

    def test_loaded_package_does_not_replace_the_tree(self):
        # A test process can hold the installed package before the check runs.
        loaded = ModuleType("caliper")
        loaded.__spec__ = spec_from_file_location("caliper", Path("sdk/python/caliper/__init__.py").resolve())
        self.write(self.source, self.bad)
        with patch.dict(sys.modules, {"caliper": loaded}):
            self.assertIn(self.source, {path for path, detail in self.findings()})
            self.assertIs(sys.modules["caliper"], loaded)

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
        "sdk/js/package.json": '{"name":"@caliper/view","exports":{".":{},"./probe":{}}}',
        "web/package.json": '{"name":"@caliper/web"}',
        "web/tsconfig.json": '{"compilerOptions":{"paths":{"private-client":["../sdk/js/client/probe.ts"]}}}',
        "web/src/page/viewer.ts": "import '@caliper/view'; import type { Client } from '@caliper/view/probe';",
        "web/test/probe.ts": "import '@caliper/view/probe';",
        "sdk/js/protocol/message.ts": "export {};",
    }

    def test_web_can_use_the_declared_entry_points(self):
        self.assertFalse(self.findings())

    def test_undeclared_entry_point_fails_for_source_and_type_imports(self):
        source = "web/src/page/private.ts"
        types = "web/src/page/private-types.ts"
        self.write(source, "import '@caliper/view/missing';")
        self.write(types, "import type { Client } from '@caliper/view/missing';")
        found = self.findings()
        self.assertEqual({source, types}, {path for path, detail in found})
        self.assertEqual(found.total(), 2)

    def test_packages_reject_private_and_reverse_imports(self):
        cases = {
            "web/src/page/direct.ts": "import '../../../sdk/js/client/probe.js';",
            "web/test/types.ts": "import type { Client } from '../../sdk/js/client/probe.js';",
            "web/test/alias.ts": "import 'private-client';",
            "web/test/private.ts": "export * from '@caliper/view/client/probe';",
            "web/test/helpers.ts": "import '@caliper/view/testing';",
            "web/src/page/types.ts": "type Client = import('@caliper/view/internal').Client;",
            "web/test/lazy.mjs": "import('../../sdk/js/client/probe.js');",
            "web/build.mjs": "import '../sdk/js/build.mjs';",
            "sdk/js/tests/reverse.ts": "import type { Page } from '../../../web/test/probe.js';",
            "sdk/js/client/reverse.ts": "import '@caliper/web';",
        }
        for path, source in cases.items():
            self.write(path, source)
        found = self.findings()
        self.assertEqual(set(cases), {path for path, detail in found})
        self.assertEqual(found.total(), len(cases))

    def test_type_import_in_a_new_folder_cannot_reach_the_viewer(self):
        source = "sdk/js/views/probe.ts"
        self.write(source, "import type { Page } from '../../../web/src/page/viewer.js';")
        self.assertIn(source, {path for path, detail in self.findings()})

    def test_syntax_error_is_not_an_import_violation(self):
        self.write(self.source, "const broken: = ;")
        with self.assertRaisesRegex(ValueError, "Parsing error"):
            self.findings()
