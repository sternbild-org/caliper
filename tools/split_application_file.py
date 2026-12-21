"""Split the Caliper App entry point into translation units by task.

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
    subjects = {}
    owners = {}
    for row in csv.DictReader(lines, delimiter="\t"):
        file = row["File"]
        if file in subjects or Path(file).name != file or not file.endswith(".cpp"):
            raise ValueError(f"Expected a unique local source name: {file}")
        # The intermediate split uses the same stem for each task header.
        file = Path(file).with_suffix(".h").name
        subjects[file] = row["Subject"]
        for name in row["Definitions"].split():
            if name in owners:
                raise ValueError(f"Two destinations for {name}")
            owners[name] = file
    return subjects, owners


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


def split(source, lines):
    subjects, owners = read_list(lines)
    blocks = {file: [] for file in subjects}
    start = source.index("class CaliperApp {")
    offsets = [(source.index(anchor), name) for name, anchor in HELPERS.items()]
    main = source[:offsets[0][0]]
    used = set()
    for index, (pos, name) in enumerate(offsets):
        stop = offsets[index + 1][0] if index + 1 < len(offsets) else start
        file = owners[name]
        block = source[pos:stop].rstrip()
        blocks[file].append(block)
        main += f'#include "app/application/{file}"\n'
        used.update(n for n, dest in owners.items() if dest == file and n in block)

    public = source.index("    // The builder session's workspace", start)
    private = source.index("private:\n", public)
    fields = source.index("    std::vector<std::string> instrument_dirs_;", private)
    # The address method sits between fields. Keep the declaration order
    # of all data members because it determines construction and destruction.
    address = source.index("    // The API's address", fields)
    rest = source.index("    bool pending_blueprint_home_", address)
    main += "\n" + source[start:public]
    for access, section in (
        ("", source[public:private]),
        ("private:\n", source[private + len("private:\n"):fields] + source[address:rest]),
    ):
        names = move_members(section, owners, blocks)
        destinations = {owners[name] for name in names}
        if destinations.intersection(owners[name] for name in used):
            raise ValueError("One header cannot change the access of a member")
        main += access
        for file in subjects:
            if file in destinations:
                main += f'#include "app/application/{file}"\n'
        main += "\n"
        used.update(names)

    if missing := owners.keys() - used:
        raise ValueError(f"Missing definitions: {sorted(missing)}")
    files = {}
    for file, subject in subjects.items():
        contract = f"// {subject}\n"
        if file == owners["DemoFeatureProbe"]:
            contract += "// The probe owns its workers. A failed check leaves the feature unavailable.\n"
        else:
            contract += "// CaliperApp owns the state. The frame thread handles errors within the app.\n"
        files[file] = contract + "#pragma once\n\n" + join_blocks(blocks[file]) + "\n"
    return main + source[fields:address] + source[rest:], files


# Each task names its own direct dependencies. The class header supplies
# the declarations and the complete types of its data members.
INCLUDES = {
    "application": """
        app/api/app_api.h app/api/api_server.h app/api/command_gateway.h app/api/window_captures.h
        app/application/window_input.h app/builder/app_providers.h app/builder/app_session.h
        app/builder/approval_cards.h app/builder/blueprint_page.h app/builder/blueprint_ui_driver.h
        app/builder/chat_pane.h app/builder/save_prompt.h app/pages/instrument_page.h
        app/pages/landing_screen.h app/pages/recent_workspaces.h app/platform/folder_picker.h
        app/shell/desktop_settings.h app/shell/frame_log.h app/shell/stream_attach.h cli/cli.h
        core/jobs/job_system.h protocol/base/app_paths.h runtime/instrument_host/instrument_loader.h
        runtime/instrument_host/negotiation.h runtime/live/live_attach.h runtime/live/live_controls.h
        runtime/live/live_ui_driver.h runtime/renderer/host_renderer.h
        <GLFW/glfw3.h> <condition_variable> <csignal> <cstdint> <deque> <filesystem> <memory>
        <mutex> <string> <thread> <utility> <vector>
    """,
    "main": """
        app/api/app_api.h app/platform/login_shell_env.h app/shell/shot.h cli/cli.h core/names_gen.h
        protocol/base/app_paths.h protocol/env_gen.h runtime/instrument_host/negotiation.h
        <csignal> <cstdio> <cstdlib> <cstring> <filesystem> <iostream> <string> <system_error>
    """,
    "api_calls": """
        app/api/api_server.h app/builder/app_session.h app/builder/blueprint_ui_driver.h
        <cstdint> <string>
    """,
    "api_server": """
        app/api/window_captures.h app/shell/stderr_line.h cli/cli.h core/names_gen.h
        protocol/base/app_paths.h <iostream> <string>
    """,
    "blueprint_open": """
        app/api/command_gateway.h app/application/window_title.h protocol/caliper_codes.gen.h
        <GLFW/glfw3.h> <filesystem> <string> <string_view> <utility>
    """,
    "browser_handoff": """
        app/api/app_api.h app/platform/open_url.h app/shell/stderr_line.h core/names_gen.h
        protocol/env_gen.h <cstdlib> <fstream> <iostream> <string>
    """,
    "connection_status": "",
    "demo_catalog": "",
    "demo_feature_probe": "",
    "demo_launch": "<string>",
    "desktop_menu": "",
    "file_drop": "app/builder/blueprint_page.h <filesystem> <string> <utility> <vector>",
    "frame_log": """
        app/builder/blueprint_page.h runtime/renderer/host_renderer.h
        <GLFW/glfw3.h> <cstdio> <imgui.h> <imgui_internal.h> <string>
    """,
    "frame_loop": """
        app/application/window_input.h app/builder/app_session.h app/builder/blueprint_page.h
        app/builder/blueprint_ui_driver.h app/pages/instrument_page.h app/pages/landing_screen.h
        app/pages/recent_workspaces.h app/platform/folder_picker.h app/shell/stderr_line.h
        core/jobs/job_system.h protocol/base/load_log.h protocol/env_gen.h
        runtime/instrument_host/host_services.h runtime/instrument_host/instrument_loader.h
        <GLFW/glfw3.h> <caliper/abi.h> <cstdint> <cstdlib> <imgui.h> <string> <utility> <vector>
    """,
    "instrument_catalog": """
        cli/cli.h protocol/base/app_paths.h protocol/env_gen.h runtime/instrument_host/instrument_loader.h
        runtime/instrument_host/instrument_manifest.h runtime/instrument_process/surface.h
        <cstdint> <cstdlib> <string> <utility>
    """,
    "instrument_launch": """
        app/api/app_api.h app/api/command_gateway.h app/api/process_start.h app/application/window_title.h
        app/builder/app_session.h app/builder/blueprint_page.h app/pages/instrument_page.h
        protocol/caliper_codes.gen.h runtime/instrument_host/instrument_loader.h
        runtime/instrument_host/instrument_manifest.h runtime/ui/ui_recovery.h
        <GLFW/glfw3.h> <filesystem> <string>
    """,
    "job_failures": "app/pages/instrument_page.h core/jobs/job_system.h <vector>",
    "live_attachment": """
        app/application/live_look.h app/application/window_title.h app/shell/stderr_line.h
        app/shell/stream_attach.h compute/live/live_source.h runtime/live/live_views_state.h
        <GLFW/glfw3.h> <cstdint> <string> <utility>
    """,
    "live_events": """
        app/shell/stderr_line.h runtime/embed/embed_core.h runtime/live/live_attach.h
        runtime/live/live_controls.h <string>
    """,
    "live_look": """
        runtime/live/live_controls.h runtime/live/live_views_state.h runtime/ui/sternbild_fonts.h
        runtime/ui/sternbild_theme.h <imgui.h>
    """,
    "live_page": """
        app/alive/alive_host.h app/application/live_look.h app/application/window_title.h
        app/builder/chat_pane.h app/pages/instrument_page.h app/pages/landing_screen.h
        compute/live/live_source.h protocol/env_gen.h runtime/live/live_controls.h
        runtime/ui/sternbild_theme.h runtime/ui/work_area.h <GLFW/glfw3.h> <algorithm>
        <chrono> <cmath> <cstdio> <cstdlib> <imgui.h> <imgui_internal.h> <string> <thread>
    """,
    "model_runner": "",
    "page_navigation": """
        app/application/window_title.h app/builder/blueprint_page.h app/shell/stderr_line.h
        runtime/instrument_host/instrument_loader.h runtime/instrument_host/instrument_manifest.h
        <GLFW/glfw3.h> <imgui.h> <string>
    """,
    "page_teardown": """
        app/application/window_title.h app/builder/blueprint_page.h core/jobs/job_system.h
        runtime/instrument_host/host_services.h <GLFW/glfw3.h> <string>
    """,
    "recent_workspaces": """
        app/pages/recent_workspaces.h protocol/base/app_paths.h <GLFW/glfw3.h> <chrono>
        <cstdint> <deque> <filesystem> <memory> <mutex> <string> <utility>
    """,
    "scripted_input": """
        app/builder/blueprint_ui_driver.h app/shell/stderr_line.h runtime/live/live_ui_driver.h
        <GLFW/glfw3.h> <backends/imgui_impl_glfw.h> <string> <utility> <vector>
    """,
    "shutdown": """
        core/jobs/job_system.h core/platform/mouse_latency.h runtime/embed/core_lifecycle.h
        runtime/embed/embed_core.h runtime/instrument_host/host_services.h <GLFW/glfw3.h>
    """,
    "startup": """
        app/builder/blueprint_ui_driver.h app/platform/background_process.h app/shell/stderr_line.h
        protocol/base/app_paths.h protocol/env_gen.h runtime/embed/core_lifecycle.h
        runtime/instrument_host/host_services.h runtime/live/live_ui_driver.h runtime/ui/dock_layout.h
        runtime/ui/sternbild_fonts.h runtime/ui/sternbild_theme.h <GLFW/glfw3.h> <cstdint> <cstdio>
        <cstdlib> <cstring> <imgui.h> <imgui_internal.h> <memory> <string> <utility> <vector>
    """,
    "window": """
        app/application/window_title.h core/platform/mouse_latency.h <GLFW/glfw3.h>
        <string> <utility> <vector>
    """,
    "window_close": "<GLFW/glfw3.h>",
    "window_input": "runtime/ui/sternbild_theme.h <algorithm> <cfloat> <cmath> <imgui.h> <imgui_internal.h>",
    "window_title": "core/names_gen.h <string>",
    "workspace_open": """
        app/builder/app_hooks.h app/builder/app_session.h app/builder/approval_cards.h app/builder/blueprint_page.h
        app/builder/chat_pane.h app/builder/save_prompt.h app/pages/recent_workspaces.h core/jobs/job_system.h
        runtime/instrument_host/host_services.h <filesystem> <memory> <string> <system_error> <utility>
    """,
    "workspace_paths": "<cstdlib> <filesystem> <string> <system_error>",
    "workspace_session": """
        app/api/command_gateway.h app/api/window_captures.h app/builder/app_hooks.h app/builder/app_session.h
        app/builder/approval_cards.h app/builder/blueprint_page.h app/builder/chat_pane.h app/pages/landing_screen.h
        app/shell/stderr_line.h cli/cli.h core/names_gen.h protocol/base/app_paths.h protocol/env_gen.h
        <cstdlib> <functional> <string> <utility> <vector>
    """,
    "workspace_start": """
        app/builder/app_hooks.h app/builder/app_session.h app/pages/recent_workspaces.h
        app/pages/workspace_restore.h cli/cli.h protocol/base/app_paths.h protocol/env_gen.h
        <cstdlib> <string> <utility>
    """,
}

# Match the guards of the declarations and uses. These dependencies are
# unavailable on other platforms or in builds without the builder.
BUILDER = {
    "application": """
        app/application/demo_feature_probe.h app/builder/agent_settings.h app/builder/demo_open.h
        app/shell/demo_workspace.h core/blueprint/blueprint.h core/runner/model_runner.h
        core/session/runner_commands.h core/session/session.h runtime/live/live_programs.h
        <map> <optional> <set>
    """,
    "api_calls": "core/loaders/tensor.h core/session/session.h <caliper/live_net.h> <cstddef> <utility>",
    "connection_status": """
        app/alive/alive_host.h app/builder/chat_pane.h core/platform/device_query.h
        core/session/runner_commands.h protocol/env_gen.h <algorithm> <cstddef> <cstdlib> <filesystem> <string>
    """,
    "demo_catalog": """
        app/application/demo_feature_probe.h app/pages/landing_screen.h app/shell/demo_workspace.h
        cli/cli_demo.h cli/cli_setup.h core/runner/model_runner.h protocol/base/app_paths.h
        protocol/env_gen.h runtime/instrument_host/instrument_loader.h
        <cstdlib> <filesystem> <set> <string> <utility> <vector>
    """,
    "demo_feature_probe": """
        cli/cli_setup.h core/error.h core/platform/subprocess.h <atomic> <chrono> <cstddef>
        <filesystem> <map> <memory> <mutex> <nlohmann/json.hpp> <set> <string>
        <system_error> <thread> <utility> <vector>
    """,
    "demo_launch": """
        app/builder/demo_open.h app/pages/landing_screen.h app/pages/workspace_restore.h app/shell/demo_workspace.h
        app/shell/stream_attach.h core/blueprint/blueprint.h protocol/base/app_paths.h
        <filesystem> <iostream> <system_error> <utility>
    """,
    "frame_loop": """
        app/builder/demo_open.h app/shell/demo_workspace.h core/error.h core/session/runner_commands.h
        core/session/session.h runtime/blueprint_runtime/blueprint_runtime.h runtime/loading/loading_run.h
        <algorithm> <optional>
    """,
    "instrument_catalog": """
        app/builder/demo_files.h app/shell/demo_workspace.h core/jobs/job_system.h
        runtime/instrument_host/host_services.h <caliper/services/jobs_v1.h> <iostream> <memory>
    """,
    "live_events": "core/session/event.h core/session/session.h runtime/live/live_views_state.h <cstring> <nlohmann/json.hpp> <utility>",
    "model_runner": """
        app/shell/stderr_line.h app/shell/stream_attach.h core/catalog/catalog_entry.h core/error.h
        core/runner/model_runner.h core/session/session.h <string>
    """,
    "scripted_input": "<caliper/embed.h> app/builder/blueprint_page.h core/blueprint/blueprint.h core/session/event.h core/session/session.h <optional>",
    "workspace_session": """
        app/builder/agent_settings.h app/builder/inline_chat_app.h app/shell/demo_workspace.h cli/cli_setup.h
        core/blueprint/blueprint.h core/commands/permissions.h core/error.h core/runner/model_runner.h
        core/session/piece_commands.h core/session/piece_library.h core/session/session.h
        runtime/blueprint_runtime/blueprint_runtime.h <filesystem> <memory> <optional> <system_error>
    """,
}

APPLE = {
    "application": "app/platform/desktop_menu.h",
    "desktop_menu": "app/platform/desktop_menu.h <GLFW/glfw3.h> <imgui.h> <imgui_internal.h>",
    "frame_loop": "app/platform/desktop_menu.h <memory> <sys/resource.h>",
    "live_events": "runtime/live/live_net_source.h",
    "window": "<imgui.h>",
}

APPLE_BUILDER = {
    "demo_launch": "runtime/embed/embed_core.h runtime/live/live_net_source.h runtime/live/live_views_state.h",
    "desktop_menu": "app/builder/builder_pane.h",
    "frame_log": """
        core/session/session.h core/source_gate.h runtime/blueprint_runtime/blueprint_runtime.h
        runtime/blueprint_runtime/stroke_evidence.h runtime/interface_engine/ui_vm.h
        <cstdint> <cstring> <nlohmann/json.hpp> <vector>
    """,
    "frame_loop": "runtime/live/live_net_source.h",
}


def includes(names):
    def line(name):
        return "#include " + (name if name.startswith("<") else f'"{name}"')

    return "\n".join(sorted(map(line, names.split())))


def dependencies(task):
    own = task if task in HELPERS_BY_FILE else "application"
    lines = [] if task == "application" else [f'#include "app/application/{own}.h"']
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
    "live_look": "runtime/live/live_controls.h runtime/live/live_views_state.h",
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
    # The anonymous namespaces currently enclose these helpers in main.
    text = text.removeprefix("#if CALIPER_WITH_BUILDER\n").removeprefix("namespace {\n\n")
    text = text.partition("\n}  // namespace")[0].strip()
    declarations, definitions = [], []
    end = 0
    for match in re.finditer(r"^(?:static )?([\w:]+ \w+\([^()]*\)) (\{[\s\S]*?^\})$", text, re.MULTILINE):
        declarations.append(match[1] + ";")
        definitions.append(text[end:match.start()].lstrip() + outside(match[1], "") + " " + match[2])
        end = match.end()
    if task in ("window_input", "demo_feature_probe"):
        name = "WindowPointer" if task == "window_input" else "DemoFeatureProbe"
        decl, bodies = separate_methods(text[end:].strip(), name)
        declarations.append("\n" + decl)
        definitions.extend(bodies)
    header = includes(HELPERS_BY_FILE[task]) + "\n\n" + "\n".join(declarations)
    body = "\n\n".join(definitions)
    if task == "demo_feature_probe":
        header = "#if CALIPER_WITH_BUILDER\n" + header + "\n#endif"
        body = "#if CALIPER_WITH_BUILDER\n" + body + "\n#endif"
    return header, body


def translation_units(source, files, entry):
    start = source.index("class CaliperApp {")
    end = source.index("\n};", start) + len("\n};")
    app = source[start:end]
    constructor = app[app.index("    explicit CaliperApp"):app.index("\n\n#include")]
    decl, ctor = separate_methods(constructor, "CaliperApp")
    app = app.replace(constructor, decl)
    output = {}
    for file, data in files.items():
        task = Path(file).stem
        contract, text = data.split("#pragma once\n\n")
        if task in HELPERS_BY_FILE:
            header, body = helper(task, text)
            output[file] = contract + "#pragma once\n\n" + header + "\n"
        else:
            declarations, body = task_members(text)
            app = app.replace(f'#include "app/application/{file}"', declarations)
            if task == "startup":
                body = ctor[0] + "\n\n" + body
        output[task + ".cpp"] = contract + dependencies(task) + "\n\n" + body + "\n"

    page_start = source.index("enum class AppPage")
    page = source[page_start:source.index("\n};", page_start) + len("\n};")]
    signal = source[source.index("// SIGTERM requests"):page_start].partition('extern "C"')[0].rstrip()
    handler = entry[entry.index('extern "C"'):].splitlines()[0]
    # A header-local static would give the handler and frame loop different flags.
    output["application.h"] = (
        "// The frame thread owns the desktop state. Declaration order fixes the\n"
        "// order of construction and the reverse order of destruction.\n#pragma once\n\n"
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
    rows = LIST.read_text().splitlines()
    if out.exists():
        # Accept the intermediate split too. Never overwrite an edited task source.
        if any(out.glob("*.cpp")):
            raise ValueError("Application translation units already exist")
        subjects, _ = read_list(rows)
        files = {file: (out / file).read_text() for file in subjects}
        source = (out / "application.h").read_text()
    else:
        source, files = split(entry_text, rows)
    main_text, units = translation_units(source, files, entry_text)
    out.mkdir(exist_ok=True)
    for name, content in units.items():
        (out / name).write_bytes(content.encode())
    entry.write_bytes(main_text.encode())
    for name in files.keys() - units.keys():
        (out / name).unlink(missing_ok=True)


if __name__ == "__main__":
    main()
