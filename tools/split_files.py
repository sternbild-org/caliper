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


if __name__ == "__main__":
    interface_engine()
