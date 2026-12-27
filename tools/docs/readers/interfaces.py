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


def constants(header: str) -> dict[str, str]:
    return dict(re.findall(r"^constexpr\s+\w+\s+(\w+)\s*=\s*([^;]+);", header, re.M))


def fields(header: str, first: str, last: str | None = None, *, members=False) -> Table:
    """Read the data declarations before inline methods, or a group of plain structs."""
    values = constants(header)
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


def methods(header: str, owner: str) -> Table:
    public = re.search(
        rf"^class\s+(?:CALIPER_CPP_API\s+)?{re.escape(owner)}\s*\{{\s*public:(.*?)(?:private:|^\}};)",
        header, re.M | re.S,
    )
    if not public:
        raise ValueError(f"{CPP}: missing public declarations of {owner}")
    rows = []
    for line in public[1].splitlines():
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
    columns = ("Method", "Return Type")
    return Table(columns, rows, [CPP], code=columns)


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
    match name.split():
        case ["events"]:
            return events(root)
        case ["services" | "catalog" as kind]:
            return services(root, catalog=kind == "catalog")
        case ["constants"]:
            values = constants(strip_comments((root / CPP).read_text(encoding="utf-8")))
            rows = [(key, value) for key, value in values.items() if key.startswith(("kSeries", "kDefault"))]
            if not rows:
                raise ValueError(f"{CPP}: missing series and default constants")
            columns = ("Constant", "Value")
            return Table(columns, rows, [CPP], code=columns)
        case ["fields" | "members" | "methods" as kind, owner]:
            header = strip_comments((root / CPP).read_text(encoding="utf-8"))
            if kind == "methods":
                return methods(header, owner)
            return fields(header, owner, members=kind == "members")
        case ["group", first, last]:
            return fields(strip_comments((root / CPP).read_text(encoding="utf-8")), first, last)
        case ["attributes" | "members" as kind, module, owner]:
            return element(root, module, owner, attributes=kind == "attributes")
        case _:
            raise ValueError(f"unknown interface table {name!r}")
