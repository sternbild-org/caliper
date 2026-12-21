#!/usr/bin/env python3
"""Move whole definitions from the original product files into their area files.

Run from the repository root on a checkout before the split. The script reads
each input once. Missing section markers or occupied destinations stop the move.
"""

from pathlib import Path


def sections(text, *markers):
    """Keep each section marker with the definitions that follow it."""
    starts = [text.index(marker) for marker in markers]
    if starts != sorted(set(starts)):
        raise ValueError("Source sections are out of order")
    return [text[start:end] for start, end in zip([0, *starts], [*starts, len(text)])]


def create(path, text):
    with path.open("x", encoding="utf-8") as output:
        output.write(text)


def interface_engine():
    folder = Path("src/runtime/interface_engine")
    vm = folder / "ui_vm.h"
    (_, diagnostic, lint, link, analysis, inputs, backend, results, lifetime) = sections(
        vm.read_text(), "struct UiDiagnostic {", "struct UiLintFinding {",
        "enum class UiLinkReadKind ", "using UiLinkReads =", "struct UiSeriesData {",
        "struct UiSliderOptions {", "// Resolves a zero-Luau-copy",
        "// Returns true when `code` is a runaway guard",
    )
    end = "}  // namespace caliper_ui\n"
    create(folder / "ui_frame.h", """\
// The frame owner supplies sources and receives writes and diagnostics.
// Borrowed data stays valid for the call on the frame thread.
#pragma once

#include "core/source_gate.h"
#include "runtime/draw/pick_mask.h"
#include "runtime/interface_engine/ui_limits.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

""" + diagnostic + link + "\n" + inputs + results + end)
    create(folder / "ui_backend.h", """\
// The frame thread calls the host backend with the options of each draw.
// The host owns the resources and reports failures to the caller.
#pragma once

#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_gestures.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace caliper_ui {

""" + backend + end)
    vm.write_text("""\
// Piece checks return diagnostics and can run on any thread.
// The frame thread owns each VM and receives its errors in the frame result.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"

#include <atomic>
#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

""" + lint + analysis + lifetime)


def cli():
    folder = Path("src/cli")
    header = folder / "cli.h"
    source = folder / "cli.cpp"
    (parser, helpers, copy_type, install, commands, names, make_names, new_decl,
     reports, hub, _, serve, external, dispatch, end) = sections(
        header.read_text(), "inline bool passes(", "// One file or folder that install",
        "inline bool install_all(", "// ---- caliper list ", "// ---- caliper new ",
        "inline NewInstrumentNames new_instrument_names(", "// Defined in cli.cpp",
        "// ---- caliper info ", "// ---- caliper serve ", "// SIGINT and SIGTERM's handler",
        "// Runs the hub until", "// ---- caliper build ", "// Runs a subcommand",
        "} // namespace caliper_host",
    )
    _, includes, signal, new = sections(
        source.read_text(), '#include "cli/cli.h"', 'extern "C" void caliper_serve_on_signal(',
        "int run_new(",
    )
    # The parser needs no network or file operations from the commands.
    private = ("protocol/caliper_versions.gen.h", "protocol/net/hub.h", "protocol/net/json.h")
    lines = [f'#include "{name}"' for name in private]
    lines.extend(f"#include <{name}>" for name in (
        "atomic", "iterator", "cctype", "chrono", "csignal", "cstdint", "fstream", "map", "set",
    ))
    parser, platform, context = sections(parser, "#ifdef _WIN32", "namespace caliper_host {")
    for line in lines:
        parser = parser.replace(line + "\n", "")
    parser += "#include <utility>\n\n" + context
    includes = includes.replace("#include <cctype>", "\n".join(lines))
    includes = includes.replace("namespace caliper_host {", platform + "namespace caliper_host {")
    # The public signatures and the install default stay visible to all callers.
    declarations = """\
bool install_all(const std::vector<InstallCopy>& copies, std::string& error, int fail_at = -1);

} // namespace cli_detail

int run_list(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
int run_check(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
int run_install(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

"""
    header.write_text(
        parser + copy_type + declarations + names
        + "NewInstrumentNames new_instrument_names(const std::string& arg);\n\n"
        + new_decl
        + """int run_info(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);
std::string info_json(const CliContext& ctx);
std::string instruments_json(const InstrumentLoader& loader);
int run_serve(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err);

"""
        + external + dispatch[:dispatch.index("inline ")]
        + "int run_subcommand(const CommandLine& cl, const CliContext& ctx,\n"
        + "                   std::ostream& out, std::ostream& err);\n\n" + end
    )
    implementation = (
        install.replace("int fail_at = -1", "int fail_at") + commands
        + make_names + new.removesuffix(end) + reports + hub + signal + serve
        + dispatch[dispatch.index("inline "):] + end
    )
    source.write_text(
        "// Caliper CLI runs one command on the main thread and returns its exit status.\n"
        "// The command owns its resources. The signal handler can stop the active hub.\n"
        + includes + helpers + implementation.replace("\ninline ", "\n").removeprefix("inline ")
    )


def torch():
    folder = Path("sdk/cpp/include/caliper")
    adapter = folder / "torch.hpp"
    contract, common, engine, platform, standard, tensors, watch = sections(
        adapter.read_text(), "#include <caliper/caliper.hpp>", "#include <torch/csrc/autograd/engine.h>",
        "#if defined(__APPLE__)", "#include <algorithm>", "// ---- Tensor conversion",
        "// ---- caliper::watch(",
    )
    create(folder / "detail/torch_tensor.hpp", """\
// Tensor views retain their storage. The caller supplies a session on the
// producer thread. Invalid tensors raise an exception before publication.
#pragma once

""" + common + platform + """#include <cmath>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace caliper {

""" + tensors + "}  // namespace caliper\n")
    adapter.write_text(contract + "#include <caliper/detail/torch_tensor.hpp>\n"
                       + engine + "\n" + standard + watch)

    package = Path("cmake/CaliperPackage.cmake")
    before, after = sections(package.read_text(), 'if(CMAKE_SYSTEM_NAME STREQUAL "Linux")\n    install(FILES')
    package.write_text(before + """install(FILES
    "${CMAKE_SOURCE_DIR}/sdk/cpp/include/caliper/detail/torch_tensor.hpp"
    DESTINATION include/caliper-cpp/caliper/detail
    COMPONENT cpp
)

""" + after)


def move_limits(old, new, *keys):
    # The registry matches both the exact path and the definition of each value.
    registry = Path("registry/limits.toml")
    entries = registry.read_text().split("\n[limit.")
    for key in keys:
        i, = (i for i, entry in enumerate(entries) if entry.startswith(key + "]"))
        entries[i] = entries[i].replace(old, new)
    registry.write_text("\n[limit.".join(entries))


def dataview():
    module = Path("sdk/python/caliper/_dataview.py")
    request = module.with_name("_dataview_request.py")
    contract, _, exports, limits, pending, requests, execution = sections(
        module.read_text(), "import json\n", "__all__ = [", "# The values of the wire protocol",
        "PENDING_LIMIT =", "_MEMBERS =", "# " + "-" * 75 + "\n# application on the device",
    )
    create(request, '''"""Resolve a data view request against a source offer without device access.

Callers own the input. Each call returns its own result or raises DataViewError.
"""
from __future__ import annotations

import json
import math
from dataclasses import dataclass

''' + limits + requests.rstrip() + "\n")
    module.write_text(contract + """import threading
import warnings
from collections import OrderedDict

from ._dataview_request import (
    KINDS, MAX_DIMS, MAX_SOURCES, NAME_MAX, POOL_OPS, REDUCE_OPS,
    DataViewError, Offer, SourceSpec,
    DEFAULT_MAX_EXTENT as DEFAULT_MAX_EXTENT, DEFAULT_MAX_POINTS as DEFAULT_MAX_POINTS,
    DTYPES as DTYPES, KIND_NAMES as KIND_NAMES, LIMIT_MAX_EXTENT as LIMIT_MAX_EXTENT,
    LIMIT_MAX_POINTS as LIMIT_MAX_POINTS, REQUEST_BYTES_LIMIT as REQUEST_BYTES_LIMIT,
    SERIES_RETAIN_MIN as SERIES_RETAIN_MIN,
    _check_name, _is_int, _kind, _layout, _resolve, _say, dtype_name, layout,
    parse_request, resolve,
)

""" + exports + pending + "\n\n" + execution)
    move_limits(str(module), str(request), "py_dataview_request_bytes")

    # Keep the device readback test over both halves of the original source.
    test = Path("sdk/python/tests/test_dataview.py")
    before, checks, after = sections(test.read_text(), '    tree = ast.parse((PKG / "_dataview.py")',
                                     '    init = ast.parse((PKG / "__init__.py")')
    before = before.replace("(sdk/python/caliper/_dataview.py:583)", "(in _dataview._apply)")
    checks = checks.replace('PKG / "_dataview.py"', 'PKG / module')
    test.write_text(before + '    for module in ("_dataview.py", "_dataview_request.py"):\n'
                    + "".join("    " + line for line in checks.splitlines(keepends=True)) + after)


def features():
    module = Path("sdk/python/caliper/interp/_backend.py")
    imports, dictionary, model = sections(module.read_text(), "class _LayerWeightsShim:", "class Backend:")
    create(module.with_name("_features.py"), '''"""Expose dictionary weights and apply live edits on the model thread.

The backend owns each hook group. Hooks report failures through their callbacks.
"""
from __future__ import annotations

import re
from typing import TYPE_CHECKING

import torch

from .._codes_gen import INTERVENE_BAD_REQUEST
from .._intervention_protocol import InterventionError
from ._memory import autorelease_scope

if TYPE_CHECKING:
    from ._backend import Backend


''' + dictionary.rstrip() + "\n")
    imports = imports.replace("INTERVENE_BAD_REQUEST, INTERVENE_UNKNOWN_DICTIONARY",
                              "INTERVENE_UNKNOWN_DICTIONARY")
    module.write_text(imports.replace("from ._graph import (",
                                     "from ._features import DictionaryView, _FeatureHook, _FeatureLayerGroup\n"
                                     "from ._graph import (") + model)


def feature_index():
    module = Path("sdk/python/caliper/interp/_index.py")
    build = module.with_name("_index_build.py")
    imports, format_values, query_limits, schema, queries = sections(
        module.read_text(), "INDEX_VERSION =", "WINDOW_TOKENS =", "MAX_TOKENS =",
        "class _PromotedLabelsMixin:",
    )
    create(build, '''"""Create a feature index on disk and define its record format.

The caller owns the model thread. A failed build removes its staging directory.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil

import numpy as np
import torch

from ._memory import autorelease_scope as _device_scope

''' + format_values + schema.rstrip() + "\n")
    imports = imports.replace("import shutil\n", "")
    module.write_text(imports + """from ._index_build import (
    INDEX_VERSION, TOP_EXAMPLES, _DOCUMENT, _encode_batch_layers, _output_embedding_weight,
    _positive_integer, _stable_topk,
    MAX_TOKENS as MAX_TOKENS, _TopTable as _TopTable, _tokenizer_hash as _tokenizer_hash,
    build_index as build_index,
)

""" + query_limits + "\n\n" + queries)
    move_limits(str(module), str(build), "py_interp_index_max_tokens", "py_interp_top_examples")


if __name__ == "__main__":
    interface_engine()
    cli()
    torch()
    dataview()
    features()
    feature_index()
