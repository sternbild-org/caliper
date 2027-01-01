"""Read public SDK declarations without loading the SDK or executing member bodies.

Each call owns its source data and reports missing or unsupported declarations
with ValueError. The C reference hook supplies the same parser as the site.
"""

import ast
import re
from decimal import Decimal
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs import check_api_reference as api
from tools.docs.generate_piece_reference import eval_cpp_expr
from tools.docs.readers import Table
from tools.docs.readers.registry import active

C = api.load_hook(Path(__file__).resolve().parents[3])
CPP = "sdk/cpp/include/caliper/caliper.hpp"
SUGAR = "sdk/instrument/include/caliper/caliper.hpp"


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


def constexpr_names(header: str) -> list[str]:
    return re.findall(r"^constexpr\s+\w+\s+(\w+)\s*=", header, re.M)


def registered_defaults(root: Path, names: list[str]) -> tuple[dict[str, str], list[str]]:
    """Read only the limits used by this table."""
    # The ring value is the network count. The SDK declares the local capacity
    # separately. The registry checks that copy but gives its floor only as prose.
    keys = {
        "kSeriesNetworkRetain": "py_series_retained_ring",
        "kDefaultRateHz": "py_default_rate_hz",
        "kDefaultMaxConnections": "py_net_max_connections",
        "kDefaultHistogramBins": "cpp_default_histogram_bins",
        "kDefaultWaitConnectedMs": "py_net_wait_connected_s",
    }
    selected = [name for name in names if name in keys]
    if not selected:
        return {}, [CPP]
    source, entries = active(root, "limits")
    values = {}
    for name in selected:
        key = keys[name]
        value = entries.get(key, {}).get("value")
        if type(value) not in (int, float):
            raise ValueError(f"{source}: expected an active number for {key} ({name}), got {value!r}")
        if name == "kDefaultWaitConnectedMs":
            # The registry gives seconds. The SDK takes whole milliseconds.
            milliseconds = Decimal(str(value)) * 1000
            if not milliseconds.is_finite() or milliseconds != milliseconds.to_integral_value():
                raise ValueError(f"{source}: {key} ({value} s) is not a whole number of milliseconds")
            value = int(milliseconds)
        values[name] = str(value)
    return values, [CPP, source]


def constexpr_initializer(header: str, name: str) -> str:
    match = re.search(rf"^constexpr\s+\w+\s+{name}\s*=\s*([^;]+);", header, re.M)
    if not match:
        raise ValueError(f"{CPP}: missing initializer for {name}")
    return match[1]


def constants(root: Path, header: str, prefixes: tuple[str, ...]) -> Table:
    names = [name for name in constexpr_names(header)
             if name.startswith(prefixes or ("kSeries", "kDefault"))]
    values, sources = registered_defaults(root, names)
    rows = []
    for name in names:
        # Only the C++ declaration gives the spelling of the shift expression.
        if name == "kSeriesNetworkRetain":
            expression = constexpr_initializer(header, name)
            value = f"{values[name]} ({expression})" if prefixes else expression
        elif name in values:
            value = values[name]
        else:
            value = constexpr_initializer(header, name)
            if prefixes and (shift := re.fullmatch(r"size_t\((\d+)\)\s*<<\s*(\d+)", value)):
                value = f"{int(shift[1]) << int(shift[2])} ({value})"
        rows.append((name, value))
    if not rows:
        raise ValueError(f"{CPP}: no constants for {prefixes}")
    columns = ("Constant", "Value")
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


def fields(header: str, first: str, last: str | None = None, *, members=False) -> Table:
    """Read the data declarations before inline methods, or a group of plain structs."""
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
            row = (name, kind, field_default(kind, initializer))
            rows.append((owner, *row) if last else row)
        if owner == (last or first):
            columns = ("Member", "Type") if members else ("Field", "Type", "Default")
            if last:
                columns = ("Struct", *columns)
            return Table(columns, rows, [CPP], code=columns)
    raise ValueError(f"{CPP}: missing struct {last if rows else first}")


def field_defaults(root: Path, header: str, first: str, last: str | None = None) -> Table:
    table = fields(header, first, last)
    defaults = {row[-1] for row in table.rows}
    names = [name for name in constexpr_names(header) if name in defaults]
    if not names:
        return table
    values, sources = registered_defaults(root, names)
    for name in names:
        if name not in values:
            # A field count has no byte unit or digit separators.
            expr = re.sub(r"size_t\((\d+)\)", r"\1", constexpr_initializer(header, name))
            values[name] = eval_cpp_expr(expr).partition(" (")[0].replace(",", "")
    rows = [(*row[:-1], values.get(row[-1], row[-1])) for row in table.rows]
    return Table(table.columns, rows, sources, code=table.code)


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


def element(root: Path, module: str, owner: str) -> Table:
    if not re.fullmatch(r"[\w-]+", module):
        raise ValueError(f"unknown element module {module!r}")
    source = f"sdk/js/{module}.ts"
    code = strip_comments((root / source).read_text(encoding="utf-8"))
    body = re.search(rf"^export class {re.escape(owner)} extends HTMLElement\s*\{{(.*?)^\}}", code, re.M | re.S)
    if not body:
        raise ValueError(f"{source}: missing element {owner}")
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


def data_view_arguments(root: Path) -> Table:
    sources = ["sdk/python/caliper/_stream_calls.py", "sdk/python/caliper/_data_view_calls.py"]
    calls = ("show", "points", "histogram", "offer")
    defaults = {}
    for path in sources:
        module = ast.parse((root / path).read_text(encoding="utf-8"), filename=path)
        for node in module.body:
            if isinstance(node, ast.FunctionDef) and node.name in calls:
                args = node.args
                # The last positional parameters have defaults. Keyword-only defaults align by index.
                positional = zip(args.args[-len(args.defaults):], args.defaults)
                keywords = zip(args.kwonlyargs, args.kw_defaults)
                defaults[node.name] = {arg.arg: ast.unparse(value) for arg, value in [*positional, *keywords]
                                       if value is not None}
    rows = []
    for key in ("dims", "data_view"):
        values = {defaults[call][key] for call in calls}
        if len(values) != 1:
            raise ValueError(f"data view calls disagree on the default for {key}")
        rows.append((key, values.pop()))
    return Table(("Argument", "Default"), rows, sources, code={"Argument", "Default"})


def read(name: str, root: Path) -> Table:
    def header():
        return strip_comments((root / CPP).read_text(encoding="utf-8"))

    match name.split():
        case ["data", "view", "arguments"]:
            return data_view_arguments(root)
        case ["descriptor"]:
            path = "sdk/instrument/include/caliper/abi.h"
            macros = C.parse_header(str(root / path)).of("macro")
            symbol, = (ast.literal_eval(m.value) for m in macros if m.name == "CALIPER_DESCRIPTOR_SYMBOL")
            # The macro in the C++ header declares the exported function across continued lines.
            header_text = strip_comments((root / SUGAR).read_text(encoding="utf-8")).replace("\\\n", "")
            export = re.search(rf'extern\s+"C"\s+CALIPER_EXPORT\s+([^;{{}}]+?)\s+{re.escape(symbol)}(\([^)]*\))', header_text)
            if not export:
                raise ValueError(f"{SUGAR}: missing export for {symbol}")
            return Table(("Call", "Signature"), [(symbol, f"{export[1]} {export[2]}")],
                         [path, SUGAR], code={"Call", "Signature"})
        case ["events"]:
            source = "sdk/c/include/caliper/embed.h"
            declarations = C.parse_header(str(root / source)).of("enum")
            for enum in declarations:
                if enum.name == "CaliperEventType":
                    return Table(("Event",), [(item.name,) for item in enum.members], [source], code={"Event"})
            raise ValueError(f"{source}: missing CaliperEventType")
        case ["services" | "catalog" as kind]:
            return services(root, catalog=kind == "catalog")
        case ["wrappers"]:
            return wrappers(root)
        case ["constants", *prefixes]:
            return constants(root, header(), tuple(prefixes))
        case ["members", owner]:
            return fields(header(), owner, members=True)
        case ["fields", owner]:
            return field_defaults(root, header(), owner)
        case ["group", first, last]:
            return field_defaults(root, header(), first, last)
        case ["methods", owner]:
            return methods(header(), owner)
        case ["methods", owner, first, last]:
            return methods(header(), owner, first, last)
        case ["transports", owner, first, last]:
            return transports(header(), owner, first, last)
        case ["members", module, owner]:
            return element(root, module, owner)
        case _:
            raise ValueError(f"unknown interface table {name!r}")
