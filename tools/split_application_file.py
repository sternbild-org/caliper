"""Split the Caliper App entry point into translation units by area.

Run with the root of the original source tree or its intermediate header
split. The adjacent application_files.tsv lists the destination of each
definition. Edit the resulting C++ sources directly after the migration.
"""

import argparse
import csv
import re
from pathlib import Path

LIST = Path(__file__).with_name("application_files.tsv")

# Move file-scope helpers as complete blocks, including anonymous namespaces
# and the builder guard. Both determine the visibility of the definitions.
HELPERS = {
    "app_window_title": "static std::string app_window_title(",
    "house_controls_look": "// The live page's run bar",
    "paths_refer_same": "#if CALIPER_WITH_BUILDER\nnamespace {",
    "zoom_shortcuts": "namespace {\n\nvoid zoom_shortcuts(",
}

# Direct members of this class start and end at the same indentation.
# Nested code, including lambdas and literal braces, stays opaque.
MEMBER = re.compile(
    r"(?P<directive>^#.*$)|"
    r"(?:^    //.*\n\n?)*"
    r"^    (?:static )?(?:constexpr )?(?:const )?(?:enum class|[\w:<>*]+) (?P<name>\w+)"
    r"(?:\([^()]*\)(?: const)?)? "
    r"(?:\{(?:[^\n]*\}|\n[\s\S]*?^    \});?|=\n(?:        .*\n)*?        .*;)$",
    re.MULTILINE,
)


def read_list(lines):
    # A section is a header on the intermediate base. Several sections
    # can share a source file, but each definition needs one destination.
    sections = {}
    owners = {}
    for row in csv.DictReader(lines, delimiter="\t"):
        file = row["File"]
        section = row["Section"]
        if Path(file).name != file or not file.endswith(".cpp"):
            raise ValueError(f"Expected a local source name: {file}")
        if not section.isidentifier() or section in sections:
            raise ValueError(f"Expected a unique section: {section}")
        sections[section] = file
        for name in row["Definitions"].split():
            if name in owners:
                raise ValueError(f"Two destinations for {name}")
            owners[name] = section
    return sections, owners


def move_members(source, owners, blocks):
    """Group one access section, retaining the guards around its members."""
    end = 0
    used = set()
    # Track the destinations in each conditional. A block can span files,
    # but only files with members in it need its directives.
    groups = []
    for match in MEMBER.finditer(source):
        gap = source[end:match.start()].strip()
        if gap:
            raise ValueError(f"Unrecognized member: {gap}")
        end = match.end()
        directive = match["directive"]
        if directive:
            if directive.startswith("#if"):
                groups.append((directive, {}))
            elif directive == "#else":
                guard, emitted = groups.pop()
                groups.append((guard + "\n#else", emitted))
            elif directive == "#endif":
                for file in groups.pop()[1]:
                    blocks[file].append("#endif")
            else:
                raise ValueError(f"Unexpected directive: {directive}")
            continue
        name = match["name"]
        if name not in owners:
            raise ValueError(f"No destination for {name}")
        used.add(name)
        file = owners[name]
        for guard, emitted in groups:
            if file not in emitted:
                blocks[file].append(guard)
            elif emitted[file] != guard:
                blocks[file].append("#else")
            emitted[file] = guard
        blocks[file].append(match[0])
    if groups or source[end:].strip():
        raise ValueError("Incomplete access section")
    return used


def join_blocks(blocks):
    content = []
    for block in blocks:
        if content and block not in ("#endif", "#else") and not content[-1].startswith(("#if", "#else")):
            content.append("")
        content.append(block)
    return "\n".join(content)


def split(source, sections, owners):
    """Recover the same sections from the original and intermediate trees."""
    blocks = {name: [] for name in sections}
    start = source.index("class CaliperApp {")
    offsets = [(source.index(anchor), name) for name, anchor in HELPERS.items()]
    used = set()
    for index, (pos, name) in enumerate(offsets):
        stop = offsets[index + 1][0] if index + 1 < len(offsets) else start
        file = owners[name]
        block = source[pos:stop].rstrip()
        blocks[file].append(block)
        used.update(n for n, dest in owners.items() if dest == file and n in block)

    public = source.index("    // The builder session's workspace", start)
    private = source.index("private:\n", public)
    fields = source.index("    std::vector<std::string> instrument_dirs_;", private)
    # The address method sits between fields. Keep the declaration order
    # of all data members because it determines construction and destruction.
    address = source.index("    // The API's address", fields)
    rest = source.index("    bool pending_blueprint_home_", address)
    access = {}
    for label, section in (
        ("public", source[public:private]),
        ("private", source[private + len("private:\n"):fields] + source[address:rest]),
    ):
        names = move_members(section, owners, blocks)
        destinations = {owners[name] for name in names}
        if destinations.intersection(owners[name] for name in used):
            raise ValueError("One section cannot change the access of a member")
        access.update(dict.fromkeys(destinations, label))
        used.update(names)

    if missing := owners.keys() - used:
        raise ValueError(f"Missing definitions: {sorted(missing)}")
    return source[:public] + source[fields:address] + source[rest:], access, {
        name: join_blocks(parts) for name, parts in blocks.items()
    }


def read_headers(folder, sections):
    """Recover the access of each section before removing its include."""
    source = (folder / "application.h").read_text()
    access = {}
    files = {}
    label = None
    for line in source.splitlines():
        if line in ("public:", "private:"):
            label = line[:-1]
        match = re.fullmatch(r'#include "app/application/(\w+)\.h"', line)
        if match:
            name = match[1]
            if label:
                access[name] = label
            files[name] = (folder / (name + ".h")).read_text().split("#pragma once\n\n")[1].rstrip()
    if files.keys() != sections.keys():
        raise ValueError("Section list does not match the intermediate headers")
    return source, access, files


# Each translation unit names its direct dependencies. The builder and
# platform headers require the same guards as the code that uses them.
INCLUDES = {
    "application": """
        app/api/api_server.h app/api/app_api.h app/api/command_gateway.h app/api/window_captures.h
        app/application/window_input.h app/builder/app_providers.h app/builder/app_session.h
        app/builder/approval_cards.h app/builder/blueprint_page.h app/builder/blueprint_ui_driver.h
        app/builder/chat_pane.h app/builder/save_prompt.h app/pages/instrument_page.h
        app/pages/landing_screen.h app/pages/recent_workspaces.h app/platform/folder_picker.h
        app/shell/desktop_settings.h app/shell/frame_log.h app/shell/stream_attach.h cli/cli.h
        core/jobs/job_system.h protocol/base/app_paths.h runtime/instrument_host/instrument_loader.h
        runtime/instrument_host/negotiation.h runtime/live/live_attach.h runtime/live/live_controls.h
        runtime/live/live_ui_driver.h runtime/renderer/host_renderer.h <GLFW/glfw3.h>
        <condition_variable> <csignal> <cstdint> <deque> <filesystem> <memory> <mutex> <string> <thread>
        <utility> <vector>
    """,
    "main": """
        app/api/app_api.h app/platform/login_shell_env.h app/shell/shot.h cli/cli.h core/names_gen.h
        protocol/base/app_paths.h protocol/env_gen.h runtime/instrument_host/negotiation.h <csignal>
        <cstdio> <cstdlib> <cstring> <filesystem> <iostream> <string> <system_error>
    """,
    "application.cpp": """
        app/application/window_input.h app/application/window_title.h app/builder/blueprint_ui_driver.h
        app/platform/background_process.h app/shell/stderr_line.h core/jobs/job_system.h core/names_gen.h
        core/platform/mouse_latency.h protocol/base/app_paths.h protocol/env_gen.h
        runtime/embed/core_lifecycle.h runtime/embed/embed_core.h runtime/instrument_host/host_services.h
        runtime/live/live_ui_driver.h runtime/ui/dock_layout.h runtime/ui/sternbild_fonts.h
        runtime/ui/sternbild_theme.h <GLFW/glfw3.h> <algorithm> <cfloat> <cmath> <cstdint> <cstdio>
        <cstdlib> <cstring> <imgui.h> <imgui_internal.h> <memory> <string> <utility> <vector>
    """,
    "frame_loop.cpp": """
        app/application/window_input.h app/builder/app_session.h app/builder/blueprint_page.h
        app/builder/blueprint_ui_driver.h app/pages/instrument_page.h app/pages/landing_screen.h
        app/pages/recent_workspaces.h app/platform/folder_picker.h app/shell/stderr_line.h
        core/jobs/job_system.h protocol/base/load_log.h protocol/env_gen.h
        runtime/instrument_host/host_services.h runtime/instrument_host/instrument_loader.h
        runtime/live/live_ui_driver.h runtime/renderer/host_renderer.h <GLFW/glfw3.h>
        <backends/imgui_impl_glfw.h> <caliper/abi.h> <cstdint> <cstdio> <cstdlib> <imgui.h>
        <imgui_internal.h> <string> <utility> <vector>
    """,
    "workspace.cpp": """
        app/api/command_gateway.h app/api/window_captures.h app/builder/app_hooks.h
        app/builder/app_session.h app/builder/approval_cards.h app/builder/blueprint_page.h
        app/builder/chat_pane.h app/builder/save_prompt.h app/pages/landing_screen.h
        app/pages/recent_workspaces.h app/pages/workspace_restore.h app/shell/stderr_line.h cli/cli.h
        core/jobs/job_system.h core/names_gen.h protocol/base/app_paths.h protocol/env_gen.h
        runtime/instrument_host/host_services.h <GLFW/glfw3.h> <chrono> <cstdint> <cstdlib> <deque>
        <filesystem> <functional> <memory> <mutex> <string> <system_error> <utility> <vector>
    """,
    "instruments.cpp": """
        app/api/app_api.h app/api/command_gateway.h app/api/process_start.h
        app/application/window_title.h app/builder/app_session.h app/builder/blueprint_page.h
        app/pages/instrument_page.h app/shell/stderr_line.h cli/cli.h core/jobs/job_system.h
        protocol/base/app_paths.h protocol/caliper_codes.gen.h protocol/env_gen.h
        runtime/instrument_host/host_services.h runtime/instrument_host/instrument_loader.h
        runtime/instrument_host/instrument_manifest.h runtime/instrument_process/surface.h
        runtime/ui/ui_recovery.h <GLFW/glfw3.h> <cstdint> <cstdlib> <filesystem> <imgui.h> <string>
        <string_view> <utility>
    """,
    "demos.cpp": "<string>",
    "live.cpp": """
        app/alive/alive_host.h app/application/window_title.h app/builder/chat_pane.h
        app/pages/instrument_page.h app/pages/landing_screen.h app/shell/stderr_line.h
        app/shell/stream_attach.h compute/live/live_source.h protocol/env_gen.h
        runtime/embed/embed_core.h runtime/live/live_attach.h runtime/live/live_controls.h
        runtime/live/live_views_state.h runtime/ui/sternbild_fonts.h runtime/ui/sternbild_theme.h
        runtime/ui/work_area.h <GLFW/glfw3.h> <algorithm> <chrono> <cmath> <cstdint> <cstdio> <cstdlib>
        <imgui.h> <imgui_internal.h> <string> <thread> <utility>
    """,
    "api.cpp": """
        app/api/api_server.h app/api/app_api.h app/api/window_captures.h app/builder/app_session.h
        app/builder/blueprint_ui_driver.h app/platform/open_url.h app/shell/stderr_line.h cli/cli.h
        core/names_gen.h protocol/base/app_paths.h protocol/env_gen.h <cstdint> <cstdlib> <fstream>
        <iostream> <string>
    """,
}

BUILDER = {
    "application": """
        app/application/demo_feature_probe.h app/builder/agent_settings.h app/builder/demo_open.h
        app/shell/demo_workspace.h core/blueprint/blueprint.h core/runner/model_runner.h
        core/session/runner_commands.h core/session/session.h runtime/live/live_programs.h <map>
        <optional> <set>
    """,
    "application.cpp": "app/application/demo_feature_probe.h",
    "frame_loop.cpp": """
        app/alive/alive_host.h app/application/demo_feature_probe.h app/builder/chat_pane.h
        app/builder/demo_open.h app/shell/demo_workspace.h core/blueprint/blueprint.h core/error.h
        core/platform/device_query.h core/session/event.h core/session/runner_commands.h
        core/session/session.h runtime/blueprint_runtime/blueprint_runtime.h
        runtime/loading/loading_run.h <algorithm> <caliper/embed.h> <cstddef> <filesystem> <optional>
    """,
    "workspace.cpp": """
        app/builder/agent_settings.h app/builder/inline_chat_app.h app/shell/demo_workspace.h
        cli/cli_setup.h core/blueprint/blueprint.h core/commands/permissions.h core/error.h
        core/runner/model_runner.h core/session/piece_commands.h core/session/piece_library.h
        core/session/session.h runtime/blueprint_runtime/blueprint_runtime.h <optional>
    """,
    "instruments.cpp": """
        app/builder/demo_files.h app/shell/demo_workspace.h <caliper/services/jobs_v1.h> <iostream>
        <memory>
    """,
    "demos.cpp": """
        app/application/demo_feature_probe.h app/builder/demo_open.h app/pages/landing_screen.h
        app/pages/workspace_restore.h app/shell/demo_workspace.h app/shell/stream_attach.h cli/cli_demo.h
        cli/cli_setup.h core/blueprint/blueprint.h core/error.h core/platform/subprocess.h
        core/runner/model_runner.h protocol/base/app_paths.h protocol/env_gen.h
        runtime/instrument_host/instrument_loader.h <atomic> <chrono> <cstddef> <cstdlib> <filesystem>
        <iostream> <map> <memory> <mutex> <nlohmann/json.hpp> <set> <system_error> <thread> <utility>
        <vector>
    """,
    "live.cpp": """
        core/catalog/catalog_entry.h core/error.h core/runner/model_runner.h core/session/event.h
        core/session/session.h <cstring> <nlohmann/json.hpp>
    """,
    "api.cpp": """
        core/loaders/tensor.h core/session/session.h <caliper/live_net.h> <cstddef> <utility>
    """,
}

APPLE = {
    "application": "app/platform/desktop_menu.h",
    "application.cpp": "app/platform/desktop_menu.h",
    "frame_loop.cpp": "app/platform/desktop_menu.h <memory> <sys/resource.h>",
    "live.cpp": "runtime/live/live_net_source.h",
}

APPLE_BUILDER = {
    "application.cpp": "app/builder/builder_pane.h",
    "frame_loop.cpp": """
        core/source_gate.h runtime/blueprint_runtime/stroke_evidence.h runtime/interface_engine/ui_vm.h
        runtime/live/live_net_source.h <cstring> <nlohmann/json.hpp>
    """,
    "demos.cpp": """
        runtime/embed/embed_core.h runtime/live/live_net_source.h runtime/live/live_views_state.h
    """,
}


def includes(names):
    def line(name):
        return "#include " + (name if name.startswith("<") else f'"{name}"')

    return "\n".join(sorted(map(line, names.split())))


def dependencies(task):
    lines = [] if task == "application" else ['#include "app/application/application.h"']
    if INCLUDES[task]:
        lines.append(includes(INCLUDES[task]))
    for guard, group in (
        ("CALIPER_WITH_BUILDER", BUILDER),
        ("defined(__APPLE__)", APPLE),
        ("defined(__APPLE__) && CALIPER_WITH_BUILDER", APPLE_BUILDER),
    ):
        if task in group:
            lines.extend([f"#if {guard}", includes(group[task]), "#endif"])
    if task == "main":
        lines.extend(["#ifdef _WIN32", "#include <io.h>", "#else", "#include <unistd.h>",
                      "#ifdef __APPLE__", includes("runtime/live/live_net_source.h <algorithm> <utility>"),
                      "#endif", "#endif"])
    return "\n".join(lines)


# These are the only helpers used across translation units. Give each type
# and function external linkage so all users see the same declaration.
HELPERS_BY_FILE = {
    "window_title": "<string>",
    "window_input": "<cfloat> <imgui.h> runtime/ui/sternbild_theme.h",
    "demo_feature_probe": "<atomic> <map> <memory> <mutex> <string> <thread> <vector>",
}


def unindent(text):
    # Preprocessor directives already start in column one.
    return re.sub("^    ", "", text, flags=re.MULTILINE)


def outside(signature, scope):
    # Default arguments belong to the declaration. Only the declaration of
    # a member can carry static or explicit.
    signature = re.sub(r"^(?:static|explicit) ", "", signature)
    signature = re.sub(r' = (?:true|false|\{(?:"ui")?\})', "", signature)
    qualified = re.sub(r"(~?\w+)\(", lambda m: scope + m[0], signature, count=1)
    # Keep continuation lines aligned to the first argument.
    return qualified.replace("\n", "\n" + " " * len(scope))


def separate_methods(text, scope):
    """Leave declarations in a class and move complete bodies to file scope."""
    definitions = []
    # The source has one indentation level per class. Constructors can also
    # have a member initializer list, including the recent workspace worker.
    method = re.compile(
        r"(?P<comments>(?:^    //.*\n\n?)*)"
        r"^    (?P<head>(?:(?:static|explicit) )?(?:const )?(?:[\w:<>*]+ )?~?\w+\([^()]*\)(?: const)?)"
        r"(?P<body>(?:\n? +: [^\n]*)? \{(?:[^\n]*\}|\n[\s\S]*?^    \}))$",
        re.MULTILINE,
    )

    def replace(match):
        signature = unindent(match["head"])
        definitions.append(unindent(match["comments"]) + outside(signature, scope + "::") + unindent(match["body"]))
        return "    " + match["head"] + ";"

    declarations = method.sub(replace, text)
    return re.sub(r"(?<=;)\n\n(?=    (?:~|void |bool ))", "\n", declarations), definitions


def task_members(text):
    declarations, definitions = [], []
    end = 0
    for match in MEMBER.finditer(text):
        if text[end:match.start()].strip():
            raise ValueError(f"Unexpected class member: {text[end:match.start()]}")
        end = match.end()
        block = match[0]
        if match["directive"]:
            declarations.append(block)
            definitions.append(block)
        elif match["name"] == "RecentUpdates":
            decl, bodies = separate_methods(unindent(block), "CaliperApp::RecentUpdates")
            declarations.append(re.sub(r"^(?=.)", "    ", decl, flags=re.MULTILINE))
            definitions.extend(bodies)
        elif match["name"] == "Previous":
            # Only attachment code needs the contents of the saved session.
            declarations.append("    struct Previous;")
            definitions.append(unindent(block).replace("struct Previous {", "struct CaliperApp::Previous {"))
        elif block.endswith(";"):
            # Nested types and the frame log header are part of the class.
            declarations.append(block)
        else:
            decl, bodies = separate_methods(block, "CaliperApp")
            if not bodies:
                raise ValueError(f"Missing method body: {match['name']}")
            declarations.append(decl)
            definitions.extend(bodies)
    if text[end:].strip():
        raise ValueError(f"Unrecognized end of task: {text[end:]}")
    return "\n".join(declarations), join_blocks(definitions)


def helper(task, text):
    # Both theme functions have internal linkage and only live.cpp uses them.
    if task == "live_look":
        return None, text
    # The anonymous namespaces currently enclose these helpers in main.
    text = text.removeprefix("#if CALIPER_WITH_BUILDER\n").removeprefix("namespace {\n\n")
    text = text.partition("\n}  // namespace")[0].strip()
    declarations, definitions = [], []
    end = 0
    for match in re.finditer(r"^(?:static )?([\w:]+ \w+\([^()]*\)) (\{[\s\S]*?^\})$", text, re.MULTILINE):
        # Only the demo catalog compares Python paths.
        signature = outside(match[1], "")
        if task == "demo_feature_probe":
            signature = "static " + signature
        else:
            declarations.append(match[1] + ";")
        definitions.append(text[end:match.start()].lstrip() + signature + " " + match[2])
        end = match.end()
    if task in ("window_input", "demo_feature_probe"):
        name = "WindowPointer" if task == "window_input" else "DemoFeatureProbe"
        decl, bodies = separate_methods(text[end:].strip(), name)
        declarations.append("\n" + decl)
        definitions.extend(bodies)
    header = includes(HELPERS_BY_FILE[task]) + "\n\n" + "\n".join(declarations).lstrip()
    body = "\n\n".join(definitions)
    if task == "demo_feature_probe":
        header = "#if CALIPER_WITH_BUILDER\n" + header + "\n#endif"
        body = "#if CALIPER_WITH_BUILDER\n" + body + "\n#endif"
    return header, body


CONTRACTS = {
    "application.cpp": """// CaliperApp owns the desktop, window and input on the frame thread.
// Initialization returns false if the window or renderer cannot start.
""",
    "frame_loop.cpp": """// The frame thread drives input, draw, capture and deferred actions in order.
// CaliperApp owns the frame state and reports job failures to Activity.
""",
    "workspace.cpp": """// The frame thread owns the workspace session and reports open failures.
// The recent workspace worker returns results through a locked queue.
""",
    "instruments.cpp": """// The frame thread owns the instrument catalog and page resources.
// Launch failures return to the caller or appear on the start screen.
""",
    "demos.cpp": """// The frame thread selects and starts demos. Each Python probe owns its
// workers and leaves the feature unavailable if the check fails.
""",
    "live.cpp": """// The frame thread owns the live attachment, views and model runner.
// If a replacement fails, the app tries to restore the previous attachment.
""",
    "api.cpp": """// The frame thread serves Caliper API calls and hands pages to the browser.
// CaliperApp owns the server and returns errors to the caller.
""",
    "window_input.h": """// The frame thread keeps pointer positions in window points between polls.
// WindowPointer preserves the ImGui sentinel for an absent pointer.
""",
    "window_title.h": """// The caller owns the title. An empty detail gives the product name.
// This function uses no mutable shared state.
""",
    "demo_feature_probe.h": """// The frame thread checks optional Python packages through a probe.
// The probe owns its workers. A failed check leaves the feature unavailable.
""",
}


def translation_units(source, access, files, sections, entry):
    start = source.index("class CaliperApp {")
    fields = source.index("    std::vector<std::string> instrument_dirs_;", start)
    end = source.index("\n};", fields) + len("\n};")
    constructor = source.index("    explicit CaliperApp", start)
    decl, ctor = separate_methods(source[constructor:source.index("\n\n", constructor)], "CaliperApp")
    declarations = {"public": {}, "private": {}}
    bodies = {}
    output = {}
    for section, file in sections.items():
        text = files[section]
        if section in access:
            members, body = task_members(text)
            declarations[access[section]].setdefault(file, []).append(members)
            if section == "startup":
                body = ctor[0] + "\n\n" + body
        else:
            header, body = helper(section, text)
            if header:
                output[section + ".h"] = CONTRACTS[section + ".h"] + "#pragma once\n\n" + header + "\n"
        bodies.setdefault(file, []).append(body)

    for file, parts in bodies.items():
        output[file] = CONTRACTS[file] + dependencies(file) + "\n\n" + "\n\n".join(parts) + "\n"
    # Keep the declarations of each source together within each access section.
    def members_by_area(label):
        return "\n\n".join("\n".join(parts) for parts in declarations[label].values())

    app = "\n\n".join([
        source[start:constructor] + decl,
        members_by_area("public"),
        "private:\n" + members_by_area("private"),
        source[fields:end],
    ])

    page_start = source.index("enum class AppPage")
    page = source[page_start:source.index("\n};", page_start) + len("\n};")]
    signal = source[source.index("// SIGTERM requests"):page_start].partition('extern "C"')[0].rstrip()
    handler = entry[entry.index('extern "C"'):].splitlines()[0]
    # A header-local static would give the handler and frame loop different flags.
    output["application.h"] = (
        "// The frame thread owns the desktop state and handles startup failures.\n"
        "// Field order fixes construction and reverse destruction order.\n#pragma once\n\n"
        + dependencies("application") + "\n\n" + signal.replace("static ", "inline ")
        + "\n\n" + page + "\n\n" + app + "\n"
    )
    main = (
        "// Dispatch Caliper CLI or run Caliper App on the main thread. The entry\n"
        "// point owns the app and returns the command or startup status to the OS.\n"
        + dependencies("main") + "\n\n"
        + handler + "\n\n" + entry[entry.index("int main("):]
    )
    return main, output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="Root of the source tree before the split or with task headers")
    args = parser.parse_args()
    app = args.root / "src/app"
    entry = app / "main.cpp"
    out = app / "application"
    entry_text = entry.read_text()
    sections, owners = read_list(LIST.read_text().splitlines())
    if out.exists():
        # Never replace edited sources with the result of a second migration.
        if any(out.glob("*.cpp")):
            raise ValueError("Application translation units already exist")
        source, access, files = read_headers(out, sections)
    else:
        source, access, files = split(entry_text, sections, owners)
    main_text, units = translation_units(source, access, files, sections, entry_text)
    out.mkdir(exist_ok=True)
    for name, content in units.items():
        (out / name).write_bytes(content.encode())
    entry.write_bytes(main_text.encode())
    for name in sections:
        if name + ".h" not in units:
            (out / (name + ".h")).unlink(missing_ok=True)


if __name__ == "__main__":
    main()
