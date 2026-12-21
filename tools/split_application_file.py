"""Move the original Caliper App definitions into private task headers.

Run with the root of the unsplit tree. The adjacent application_files.tsv
names the destinations. The class stays in main.cpp for separate extraction.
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
        if file in subjects or Path(file).name != file or not file.endswith(".h"):
            raise ValueError(f"Expected a unique local header name: {file}")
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="Root of the unsplit source tree")
    args = parser.parse_args()
    app = args.root / "src/app"
    entry = app / "main.cpp"
    main_text, files = split(entry.read_bytes().decode(), LIST.read_text().splitlines())
    # A new directory prevents a second invocation from overwriting hand edits.
    out = app / "application"
    out.mkdir()
    for name, content in files.items():
        (out / name).write_bytes(content.encode())
    entry.write_bytes(main_text.encode())


if __name__ == "__main__":
    main()
