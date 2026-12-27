"""Read public SDK declarations without loading the SDK or executing member bodies.

Each call owns its source data and reports missing or unsupported declarations
with ValueError. The C reference hook supplies the same parser as the site.
"""

import ast
import re
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs import check_api_reference as api
from tools.docs.generate_piece_reference import eval_cpp_expr
from tools.docs.readers import Table

C = api.load_hook(Path(__file__).resolve().parents[3])
EMBED = "sdk/c/include/caliper/embed.h"
CPP = "sdk/cpp/include/caliper/caliper.hpp"
SUGAR = "sdk/instrument/include/caliper/caliper.hpp"


def events(root: Path) -> Table:
    header = C.parse_header(str(root / EMBED))
    kinds, = (d for d in header.of("enum") if d.name == "CaliperEventType")
    event, = (d for d in header.of("struct") if d.name == "CaliperInputEvent")
    fields = {name for member in event.members for name in member.names}
    rows = []
    for kind in kinds.members:
        # The enum comments also name types such as ImGuiKey. Only fields are inputs.
        names = [name for name in re.findall(r"`(\w+)`", kind.doc) if name in fields]
        if not names:
            raise ValueError(f"{EMBED}: no input fields for {kind.name}")
        rows.append((kind.name, ", ".join(names)))
    columns = ("Event", "Fields Read")
    return Table(columns, rows, [EMBED], code=columns)


def services(root: Path, catalog: bool) -> Table:
    # Revision numbers in the header names have numeric order, including after 9.
    def revision(path):
        return tuple(int(part) if part.isdigit() else part for part in re.split(r"(\d+)", path.name))

    sources = sorted((path.relative_to(root) for path in (root / api.SERVICES).glob("*.h")), key=revision)
    rows = []
    previous = {}
    for source in sources:
        header = C.parse_header(str(root / source))
        # A header can also declare a callback table, such as CaliperJobControl.
        # Only the service table carries the version suffix of the ID.
        ids = [d for d in header.of("macro") if re.fullmatch(r"CALIPER_\w+_V\d+(?:_\d+)*", d.name)]
        if len(ids) != 1:
            raise ValueError(f"{source}: expected one service ID")
        identifier = ast.literal_eval(ids[0].value)
        family, version = identifier.rsplit(".", 1)
        tables = [d for d in header.of("struct") if d.name.endswith(version.upper())
                  and any(m.is_function for m in d.members)]
        if len(tables) != 1:
            raise ValueError(f"{source}: expected a function table for {identifier}")
        if catalog:
            key = family, version.split("_")[0]
            rows.append((identifier, previous.get(key, "")))
            previous[key] = identifier
        else:
            rows.append((identifier, f"services/{source.name}", tables[0].name))
    if catalog:
        return Table(("Service ID", "Previous ID"), rows, sources, code={"Service ID"})
    columns = ("Service ID", "Header", "Struct")
    return Table(columns, rows, sources, code=columns)


def wrappers(root: Path) -> Table:
    service_tables = services(root, catalog=False)
    ids = {kind: identifier for identifier, _, kind in service_tables.rows}
    header = strip_comments((root / SUGAR).read_text(encoding="utf-8"))
    rows = []
    for name, body in re.findall(r"^class\s+(\w+)\s*\{(.*?)^\};", header, re.M | re.S):
        # The primary service pointer is t_. Additional pointers name later revisions.
        member = re.search(r"^private:\s*const\s+(\w+)\*\s+t_\s*=", body, re.M)
        if member:
            if member[1] not in ids:
                raise ValueError(f"{SUGAR}: unknown service table {member[1]} in {name}")
            rows.append((name, ids[member[1]]))
    if not rows:
        raise ValueError(f"{SUGAR}: no typed service wrappers")
    columns = ("Wrapper", "Service")
    return Table(columns, rows, [SUGAR, *service_tables.sources], code=columns)


def constexpr_values(header: str) -> dict[str, str]:
    return dict(re.findall(r"^constexpr\s+\w+\s+(\w+)\s*=\s*([^;]+);", header, re.M))


def constants(header: str, prefixes: tuple[str, ...]) -> Table:
    rows = []
    for name, value in constexpr_values(header).items():
        if name.startswith(prefixes or ("kSeries", "kDefault")):
            # The package table preserves the expression. Prefix selections also show the count.
            shift = re.fullmatch(r"size_t\((\d+)\)\s*<<\s*(\d+)", value)
            if shift and prefixes:
                value = f"{int(shift[1]) << int(shift[2])} ({value})"
            rows.append((name, value))
    if not rows:
        raise ValueError(f"{CPP}: no constants for {prefixes}")
    columns = ("Constant", "Value")
    return Table(columns, rows, [CPP], code=columns)


def field_default(kind: str, initializer: str | None) -> str:
    if initializer is not None:
        # The Type column already gives the scope of an enum constant.
        return initializer.removeprefix(kind + "::")
    # C++ default construction leaves an optional disengaged and a container empty.
    if kind.startswith("std::optional<"):
        return "unset"
    if kind == "std::string" or kind.startswith(("std::vector<", "std::map<", "std::function<")):
        return "empty"
    raise ValueError(f"unknown default for {kind}")


def fields(header: str, first: str, last: str | None = None, *, members=False) -> Table:
    """Read the data declarations before inline methods, or a group of plain structs."""
    values = constexpr_values(header)
    rows = []
    for match in re.finditer(r"^struct\s+(\w+)\s*\{(.*?)\}\s*;", header, re.M | re.S):
        owner, body = match.groups()
        if not rows and owner != first:
            continue
        if members and "{" in body:
            # The first method body follows the last data declaration.
            body = body.partition("{")[0].rpartition(";")[0]
        for declaration in body.strip().removesuffix(";").split(";"):
            field = re.fullmatch(
                r"((?:const )?[\w:]+(?:<[^;{}]+>)?\*?)\s+(\w+)(?:\s*=\s*(.+))?", declaration.strip()
            )
            if not field:
                raise ValueError(f"{CPP}: unsupported {owner} field {declaration.strip()!r}")
            kind, name, initializer = field.groups()
            if members:
                rows.append((name, kind))
                continue
            if initializer in values:
                # A field count has no byte unit or digit separators.
                expr = re.sub(r"size_t\((\d+)\)", r"\1", values[initializer])
                initializer = eval_cpp_expr(expr).partition(" (")[0].replace(",", "")
            row = (name, kind, field_default(kind, initializer))
            rows.append((owner, *row) if last else row)
        if owner == (last or first):
            columns = ("Member", "Type") if members else ("Field", "Type", "Default")
            if last:
                columns = ("Struct", *columns)
            return Table(columns, rows, [CPP], code=columns)
    raise ValueError(f"{CPP}: missing struct {last if rows else first}")


def public_section(header: str, owner: str) -> str:
    public = re.search(
        rf"^class\s+(?:CALIPER_CPP_API\s+)?{re.escape(owner)}\s*\{{\s*public:(.*?)(?:private:|^\}};)",
        header, re.M | re.S,
    )
    if not public:
        raise ValueError(f"{CPP}: missing public declarations of {owner}")
    return public[1]


def methods(header: str, owner: str, first: str | None = None, last: str | None = None) -> Table:
    rows = []
    for line in public_section(header, owner).splitlines():
        # Constructors have no return type. The conversion operator names its type.
        signature = line.partition("{")[0].strip()
        if not signature or signature.removeprefix("explicit ").startswith(owner + "("):
            continue
        conversion = re.fullmatch(r"explicit operator (\w+)\(\) const noexcept", signature)
        method = re.fullmatch(r"(\S+) ((?:\w+|operator\(\))\(.*\))(?: const)?;", signature)
        if conversion:
            rows.append((f"operator {conversion[1]}()", conversion[1]))
        elif method:
            rows.append((method[2], method[1]))
        else:
            raise ValueError(f"{CPP}: unsupported {owner} signature {signature!r}")
    if first and last:
        # The table covers a contiguous group of declarations, including both named methods.
        names = [signature.partition("(")[0] for signature, _ in rows]
        start = names.index(first)
        end = names.index(last, start)
        return Table(("Method",), [(s,) for s, _ in rows[start:end + 1]], [CPP], code={"Method"})
    columns = ("Method", "Return Type")
    return Table(columns, rows, [CPP], code=columns)


def transports(header: str, owner: str, first: str, last: str) -> Table:
    # A transport opens with its own options. Status and close calls take none.
    options = {row[0] for row in fields(header, first, last).rows}
    calls = []
    for declaration in C._split_top(public_section(header, owner), ";"):
        call = re.fullmatch(r"void\s+(\w+)\([^{}]*\bconst\s+(\w+)&\s+\w+\s*=\s*\{\}\s*\)",
                            declaration.strip())
        if call and call[2] in options:
            calls.append(call.groups())
    missing = options.difference(kind for _, kind in calls)
    if missing:
        raise ValueError(f"{CPP}: missing {owner} methods for {sorted(missing)}")
    return Table(("Transport",), [(name,) for name, _ in calls], [CPP], code={"Transport"})


def element(root: Path, module: str, owner: str, attributes: bool) -> Table:
    if not re.fullmatch(r"[\w-]+", module):
        raise ValueError(f"unknown element module {module!r}")
    source = f"sdk/js/{module}.ts"
    code = strip_comments((root / source).read_text(encoding="utf-8"))
    body = re.search(rf"^export class {re.escape(owner)} extends HTMLElement\s*\{{(.*?)^\}}", code, re.M | re.S)
    if not body:
        raise ValueError(f"{source}: missing element {owner}")
    if attributes:
        # The browser hook declares a literal array. A computed list has no static table.
        getter = re.search(
            r"^\s*static get observedAttributes\(\): string\[\]\s*\{\s*return[ \t]+"
            r"(\[[^\]]*\])\s*;?\s*\}", body[1], re.M,
        )
        if not getter:
            raise ValueError(f"{source}: expected a literal {owner}.observedAttributes list")
        try:
            names = ast.literal_eval(getter[1])
        except (ValueError, SyntaxError) as error:
            raise ValueError(f"{source}: invalid {owner}.observedAttributes list") from error
        if not names or not all(isinstance(name, str) for name in names):
            raise ValueError(f"{source}: expected attribute names in {owner}.observedAttributes")
        return Table(("Attribute",), [(name,) for name in names], [source], code={"Attribute"})

    # The public instance signatures have a return type. A getter represents
    # its property once. The browser calls the lifecycle callbacks itself.
    rows = []
    signatures = re.finditer(r"^  (?:(get|async) )?(\w+)(\([^()\n]*\)):\s*([^{}\n]+?)\s*\{", body[1], re.M)
    for signature in signatures:
        modifier, name, arguments, result = signature.groups()
        if not name.endswith("Callback"):
            rows.append((name if modifier == "get" else name + arguments, result))
    if not rows:
        raise ValueError(f"{source}: no public signatures in {owner}")
    columns = ("Member", "Return Type")
    return Table(columns, rows, [source], code=columns)


def read(name: str, root: Path) -> Table:
    def header():
        return strip_comments((root / CPP).read_text(encoding="utf-8"))

    match name.split():
        case ["events"]:
            return events(root)
        case ["services" | "catalog" as kind]:
            return services(root, catalog=kind == "catalog")
        case ["wrappers"]:
            return wrappers(root)
        case ["constants", *prefixes]:
            return constants(header(), tuple(prefixes))
        case ["fields" | "members" as kind, owner]:
            return fields(header(), owner, members=kind == "members")
        case ["group", first, last]:
            return fields(header(), first, last)
        case ["methods", owner]:
            return methods(header(), owner)
        case ["methods", owner, first, last]:
            return methods(header(), owner, first, last)
        case ["transports", owner, first, last]:
            return transports(header(), owner, first, last)
        case ["attributes" | "members" as kind, module, owner]:
            return element(root, module, owner, attributes=kind == "attributes")
        case _:
            raise ValueError(f"unknown interface table {name!r}")
