// Caliper CLI runs one command on the main thread and returns its exit status.
// The command owns its resources. The signal handler can stop the active hub.
#include "cli/cli.h"
#include "cli/new_template.h"
#include "core/platform/signal_handler.h"
#include "protocol/caliper_versions.gen.h"
#include "protocol/net/hub.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include <atomic>
#include <iterator>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "protocol/platform/process.h"

namespace caliper_host {
namespace cli_detail {

inline bool passes(const InstrumentEntry& a) {
    return a.status == InstrumentStatus::Ready || a.status == InstrumentStatus::Shadowed;
}

// The order list prints the instruments in: search order, then id, then the
// highest version first.
inline std::vector<int> list_order(const InstrumentLoader& L) {
    std::vector<int> order;
    for (int i = 0; i < L.count(); i++) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
        const InstrumentEntry& a = L.at(x);
        const InstrumentEntry& b = L.at(y);
        if (a.search_rank != b.search_rank) return a.search_rank < b.search_rank;
        const std::string& ia = a.manifest.id.empty() ? a.manifest.name : a.manifest.id;
        const std::string& ib = b.manifest.id.empty() ? b.manifest.name : b.manifest.id;
        if (ia != ib) return ia < ib;
        return semver_cmp(a.manifest.version, b.manifest.version) > 0;
    });
    return order;
}

inline std::string list_id(const InstrumentEntry& a) {
    return a.manifest.id.empty() ? a.manifest.name : a.manifest.id;
}

// One line per instrument: status, id, version, kind (library or blueprint), folder,
// in columns; a refused, failed or shadowed instrument's reason on the next line,
// under the id. `notes`, when given, holds lines to print under an entry
// after its reason, or in its place for a failed entry: check's diagnostics
// of a kind = "blueprint" instrument, whose first error is the reason of a failed one.
// `only`, when given, restricts output to those indices of `L` in list order.
inline void print_entries(const InstrumentLoader& L, std::ostream& out,
                          const std::map<int, std::vector<std::string>>* notes = nullptr,
                          const std::set<int>* only = nullptr) {
    std::vector<int> order = list_order(L);
    if (only) {
        order.erase(std::remove_if(order.begin(), order.end(),
                                   [&](int idx) { return only->count(idx) == 0; }),
                    order.end());
    }
    auto id_of = [](const InstrumentEntry& a) { return list_id(a); };
    auto version_of = [](const InstrumentEntry& a) {
        return a.manifest.version.empty() ? std::string("-") : a.manifest.version;
    };
    auto kind_of = [](const InstrumentEntry& a) {
        return std::string(instrument_kind_word(a.manifest.kind));
    };
    size_t ws = 0, wi = 0, wv = 0, wk = 0;
    for (int i : order) {
        ws = std::max(ws, std::string(instrument_status_word(L.at(i).status)).size());
        wi = std::max(wi, id_of(L.at(i)).size());
        wv = std::max(wv, version_of(L.at(i)).size());
        wk = std::max(wk, kind_of(L.at(i)).size());
    }
    auto pad = [](const std::string& s, size_t w) {
        return s + std::string(w > s.size() ? w - s.size() : 0, ' ');
    };
    for (int i : order) {
        const InstrumentEntry& a = L.at(i);
        out << pad(instrument_status_word(a.status), ws) << "  " << pad(id_of(a), wi)
            << "  " << pad(version_of(a), wv) << "  " << pad(kind_of(a), wk) << "  "
            << a.folder << "\n";
        const std::vector<std::string>* lines = nullptr;
        if (notes)
            if (auto it = notes->find(i); it != notes->end()) lines = &it->second;
        // A failed kind = "blueprint" instrument's reason is its first error, which its
        // diagnostics hold too.
        const bool reason = a.status != InstrumentStatus::Ready && !a.status_text.empty() &&
                            !(lines && a.status == InstrumentStatus::Failed);
        if (reason) out << std::string(ws + 2, ' ') << a.status_text << "\n";
        if (lines)
            for (const std::string& line : *lines) out << std::string(ws + 2, ' ') << line << "\n";
    }
}

// Scans one folder and prints it; the number of instruments that do not pass.
// A kind = "blueprint" instrument that passes the listing checks is then validated in full
// (InstrumentLoader::check_blueprint), and its diagnostics are printed under it with
// their lines and columns; one with an error fails.
inline int check_folder(const std::string& folder, InstrumentLoader& L,
                        std::ostream& out, std::ostream& err) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) {
        err << "caliper: not a folder: " << folder << "\n";
        return -1;
    }
    // Absolute, as list prints folders, and resolved: a build folder whose
    // manifests are in its instruments/ subfolder stands for that subfolder.
    const auto dirs = instrument_search_dirs({folder}, nullptr, "", "");
    L.scan(dirs);
    if (L.count() == 0) {
        err << "caliper: no instruments in " << dirs.front() << "\n";
        return -1;
    }
    if (resolve_instrument_folder(folder) != folder)   // its instruments/ subfolder
        out << "using the instruments in " << dirs.front() << "\n";
    std::map<int, std::vector<std::string>> notes;
    for (int i = 0; i < L.count(); i++) {
        const InstrumentEntry& a = L.at(i);
        if (a.manifest.kind != InstrumentKind::Blueprint || !passes(a)) continue;
        std::vector<BlueprintDiagnostic> found;
        L.check_blueprint(i, &found);
        const std::string file = fs::path(a.blueprint_path).filename().string();
        for (const BlueprintDiagnostic& d : found)
            notes[i].push_back(format_blueprint_diagnostic(file, d, true));
    }
    print_entries(L, out, &notes);
    int failing = 0;
    for (int i = 0; i < L.count(); i++) failing += passes(L.at(i)) ? 0 : 1;
    return failing;
}

// Writes `text` to `path` through a temporary file renamed over it.
inline bool write_file(const fs::path& path, const std::string& text) {
    const fs::path tmp = path.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << text;
        f.flush();
        if (!f) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) fs::remove(tmp, ec);
    return !ec;
}

bool install_all(const std::vector<InstallCopy>& copies, std::string& error,
                        int fail_at) {
    const std::string suffix =
        ".install-" + std::to_string(std::chrono::steady_clock::now()
                                         .time_since_epoch().count());
    struct Step {
        fs::path tmp, to, aside;
        bool moved_aside = false, placed = false;
    };
    std::vector<Step> steps;
    std::error_code ec;
    auto cleanup = [&] {
        for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
            std::error_code e;
            if (it->placed) fs::remove_all(it->to, e);
            if (it->moved_aside) fs::rename(it->aside, it->to, e);
            fs::remove_all(it->tmp, e);
        }
    };
    // Hidden temporary names: the loader never takes them for instruments.
    for (const InstallCopy& c : copies) {
        Step st;
        st.to = c.to;
        st.tmp = c.to.parent_path() / ("." + c.to.filename().string() + suffix);
        st.aside = c.to.parent_path() / ("." + c.to.filename().string() + suffix + ".old");
        steps.push_back(st);
        ec.clear();
        fs::create_directories(c.to.parent_path(), ec);
        if (!c.dir_entries.empty()) {
            if (!ec) fs::create_directories(st.tmp, ec);
            for (const auto& [src_item, rel_dst] : c.dir_entries) {
                if (ec) break;
                const fs::path dst_item = st.tmp / rel_dst;
                fs::create_directories(dst_item.parent_path(), ec);
                if (ec) break;
                std::error_code dir_ec;
                if (fs::is_directory(src_item, dir_ec))
                    fs::copy(src_item, dst_item, fs::copy_options::recursive, ec);
                else
                    fs::copy_file(src_item, dst_item, ec);
                if (ec) {
                    error = "could not copy " + src_item.string() + ": " + ec.message();
                    cleanup();
                    return false;
                }
            }
            if (ec) {
                error = "could not stage " + c.to.string() + ": " + ec.message();
                cleanup();
                return false;
            }
        } else {
            std::error_code dir_ec;
            if (!ec) {
                if (fs::is_directory(c.from, dir_ec))
                    fs::copy(c.from, st.tmp, fs::copy_options::recursive, ec);
                else
                    fs::copy_file(c.from, st.tmp, ec);
            }
            if (ec) {
                error = "could not copy " + c.from.string() + ": " + ec.message();
                cleanup();
                return false;
            }
        }
    }
    for (size_t i = 0; i < steps.size(); i++) {
        Step& st = steps[i];
        ec.clear();
        if (fs::exists(fs::symlink_status(st.to, ec))) {
            ec.clear();
            fs::rename(st.to, st.aside, ec);
            if (ec) {
                error = "could not replace " + st.to.string() + ": " + ec.message();
                cleanup();
                return false;
            }
            st.moved_aside = true;
        }
        ec.clear();
        if ((int)i == fail_at)
            ec = std::make_error_code(std::errc::io_error);
        else
            fs::rename(st.tmp, st.to, ec);
        if (ec) {
            error = "could not place " + st.to.string() + ": " + ec.message();
            cleanup();
            return false;
        }
        st.placed = true;
    }
    for (const Step& st : steps)
        if (st.moved_aside) fs::remove_all(st.aside, ec);
    return true;
}

bool is_manifest_file_arg(const fs::path& p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    const std::string name = p.filename().string();
    const std::string suffix = ".caliper.toml";
    return name.size() > suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string replace_all(std::string s, const std::string& from,
                               const std::string& to) {
    for (size_t at = s.find(from); at != std::string::npos;
         at = s.find(from, at + to.size()))
        s.replace(at, from.size(), to);
    return s;
}

} // namespace cli_detail

// ---- caliper list ----------------------------------------------------------
int run_list(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
                    std::ostream& /*err*/) {
    InstrumentLoader L(ctx.caps, ctx.data_root);
    L.set_workspace(ctx.workspace_dir);
    L.scan(instrument_search_dirs(cl.instrument_dirs, ctx.instrument_path_env, ctx.user_dir,
                                  ctx.shipped_dir, ctx.workspace_dir));
    if (L.count() == 0) {
        out << "no instruments found\n";
        return 0;
    }
    cli_detail::print_entries(L, out);
    return 0;
}

// ---- caliper check <folder> ------------------------------------------------
int run_check(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
                     std::ostream& err) {
    InstrumentLoader L(ctx.caps, ctx.data_root);
    const int failing = cli_detail::check_folder(cl.operands[0], L, out, err);
    if (failing < 0) return 1;
    out << (L.count() - failing) << " of " << L.count() << " instruments pass the checks\n";
    return failing == 0 ? 0 : 1;
}

// ---- caliper install <folder|manifest> -------------------------------------
int run_install(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
                       std::ostream& err) {
    namespace fs = std::filesystem;
    const std::string& target = cl.operands[0];
    if (target.find("://") != std::string::npos) {
        err << "caliper: install takes a local folder or manifest file, not " << target << "\n";
        return 2;
    }
    if (ctx.user_dir.empty()) {
        err << "caliper: the user instruments folder is unknown\n";
        return 1;
    }
    std::error_code ec;
    if (fs::is_directory(target, ec) && fs::exists(ctx.user_dir, ec) &&
        fs::equivalent(target, ctx.user_dir, ec)) {
        err << "caliper: " << target << " is the user instruments folder already\n";
        return 1;
    }
    InstrumentLoader L(ctx.caps, ctx.data_root);
    std::vector<int> selected;
    if (!fs::is_directory(target, ec) && cli_detail::is_manifest_file_arg(target)) {
        const fs::path manifest_path = fs::absolute(fs::path(target), ec).lexically_normal();
        const fs::path parent_dir = manifest_path.parent_path();
        if (fs::exists(ctx.user_dir, ec) && fs::equivalent(parent_dir, ctx.user_dir, ec)) {
            err << "caliper: " << parent_dir.string() << " is the user instruments folder already\n";
            return 1;
        }
        L.scan({parent_dir.string()});
        int match = -1;
        for (int i = 0; i < L.count(); i++) {
            std::error_code eq_ec;
            if (fs::equivalent(fs::path(L.at(i).manifest_path), manifest_path, eq_ec)) {
                match = i;
                break;
            }
        }
        if (match < 0) {
            err << "caliper: no instruments in " << parent_dir.string() << "\n";
            return 1;
        }
        std::map<int, std::vector<std::string>> notes;
        if (L.at(match).manifest.kind == InstrumentKind::Blueprint && cli_detail::passes(L.at(match))) {
            std::vector<BlueprintDiagnostic> found;
            L.check_blueprint(match, &found);
            const std::string file = fs::path(L.at(match).blueprint_path).filename().string();
            for (const BlueprintDiagnostic& d : found)
                notes[match].push_back(format_blueprint_diagnostic(file, d, true));
        }
        const std::set<int> only = {match};
        cli_detail::print_entries(L, out, &notes, &only);
        if (!cli_detail::passes(L.at(match))) {
            err << "caliper: nothing installed; 1 of 1 instruments do not pass the checks\n";
            return 1;
        }
        selected.push_back(match);
    } else {
        const int failing = cli_detail::check_folder(target, L, out, err);
        if (failing < 0) return 1;
        if (failing > 0) {
            err << "caliper: nothing installed; " << failing << " of " << L.count()
                << " instruments do not pass the checks\n";
            return 1;
        }
        for (int i = 0; i < L.count(); i++) selected.push_back(i);
    }

    const fs::path dest(ctx.user_dir);
    std::set<std::string> seen_stems;
    for (int i : selected) {
        const InstrumentEntry& a = L.at(i);
        const fs::path manifest(a.manifest_path);
        std::string stem = manifest.filename().string();
        stem.resize(stem.size() - std::string(".caliper.toml").size());
        if (!seen_stems.insert(stem).second) {
            err << "caliper: nothing installed; duplicate instrument stem \"" << stem << "\"\n";
            return 1;
        }
        if (a.manifest.kind == InstrumentKind::Blueprint) {
            if (stem.empty() || stem[0] == '.' || stem == "assets") {
                err << "caliper: nothing installed; unusable blueprint stem \"" << stem << "\"\n";
                return 1;
            }
            if (fs::exists(dest / stem, ec) && fs::equivalent(a.folder, dest / stem, ec)) {
                err << "caliper: " << a.folder << " is already installed in " << ctx.user_dir << "\n";
                return 1;
            }
        } else if (fs::exists(dest, ec) && fs::equivalent(a.folder, dest, ec)) {
            err << "caliper: " << a.folder << " is the user instruments folder already\n";
            return 1;
        }
    }

    fs::create_directories(ctx.user_dir, ec);
    if (!fs::is_directory(ctx.user_dir, ec)) {
        err << "caliper: cannot create " << ctx.user_dir << "\n";
        return 1;
    }
    // Per library instrument: its library, then its asset folder assets/<stem>/
    // beside the library when there is one, then its manifest last, so a manifest
    // never names a library or assets not yet in place. Per blueprint instrument:
    // a one-level subfolder <dest>/<stem>/ holding its manifest, blueprint file,
    // and optional assets/<stem>/, staged in a hidden directory and renamed into
    // place atomically. One transaction for the whole invocation: a failure
    // installs nothing.
    std::vector<cli_detail::InstallCopy> copies;
    for (int i : selected) {
        const InstrumentEntry& a = L.at(i);
        const fs::path manifest(a.manifest_path);
        std::string stem = manifest.filename().string();
        stem.resize(stem.size() - std::string(".caliper.toml").size());
        if (a.manifest.kind == InstrumentKind::Blueprint) {
            cli_detail::InstallCopy copy;
            copy.to = dest / stem;
            copy.dir_entries.push_back({manifest, fs::path(stem + ".caliper.toml")});
            copy.dir_entries.push_back({fs::path(a.blueprint_path), fs::path(a.manifest.blueprint)});
            const fs::path assets = manifest.parent_path() / "assets" / stem;
            if (fs::is_directory(assets, ec))
                copy.dir_entries.push_back({assets, fs::path("assets") / stem});
            copies.push_back(std::move(copy));
        } else {
            const fs::path lib(a.dylib_path);
            copies.push_back({lib, dest / lib.filename()});
            const fs::path assets = lib.parent_path() / "assets" / stem;
            if (fs::is_directory(assets, ec))
                copies.push_back({assets, dest / "assets" / stem});
            copies.push_back({manifest, dest / manifest.filename()});
        }
    }
    std::string why;
    if (!cli_detail::install_all(copies, why)) {
        err << "caliper: nothing installed; " << why << "\n";
        return 1;
    }
    for (int i : selected)
        out << "installed " << L.at(i).manifest.id << " " << L.at(i).manifest.version
            << " in " << dest.string() << "\n";
    return 0;
}

NewInstrumentNames new_instrument_names(const std::string& arg) {
    NewInstrumentNames n;
    const size_t dot = arg.rfind('.');
    n.short_name = dot == std::string::npos ? arg : arg.substr(dot + 1);
    n.id = dot == std::string::npos ? "dev.example." + arg : arg;
    bool ok = !n.short_name.empty() && n.short_name.size() <= 64 &&
              n.short_name[0] >= 'a' && n.short_name[0] <= 'z' &&
              n.short_name.back() != '-' && is_valid_instrument_id(n.id);
    for (char c : n.short_name)
        ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
    if (!ok) {
        n.error = "not a valid instrument name: " + arg +
                  " (use lowercase letters, digits and '-', starting with a letter, "
                  "or a full id such as com.example.my-viewer)";
        return n;
    }
    // The stem names the CMake targets <stem> and <stem>_tests, so it must
    // not be a name CMake reserves (some generators compare them without
    // case) or the name of the SDK's own target.
    std::string stem = n.short_name;
    std::replace(stem.begin(), stem.end(), '-', '_');
    static const char* const kReserved[] = {
        "all", "all_build", "clean", "depend", "edit_cache", "help", "install",
        "list_install_components", "package", "package_source", "preinstall",
        "rebuild_cache", "run_tests", "test", "zero_check"};
    for (const std::string& target : {stem, stem + "_tests"}) {
        const bool reserved =
            std::find_if(std::begin(kReserved), std::end(kReserved),
                         [&](const char* r) { return target == r; }) != std::end(kReserved) ||
            target.rfind("caliper_", 0) == 0;
        if (reserved) {
            n.error = "not a usable instrument name: " + arg + " (the CMake target \"" +
                      target + "\" is reserved; choose another name)";
            return n;
        }
    }
    bool word_start = true;
    for (char c : n.short_name) {
        if (c == '-') {
            n.stem += '_';
            n.display += ' ';
            word_start = true;
            continue;
        }
        n.stem += c;
        const char up = word_start ? (char)std::toupper((unsigned char)c) : c;
        n.display += up;
        n.class_name += up;
        word_start = false;
    }
    n.class_name += "Instrument";
    return n;
}

int run_new(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
            std::ostream& err) {
    namespace fs = std::filesystem;
    using cli_detail::replace_all;
    const NewInstrumentNames n = new_instrument_names(cl.operands[0]);
    if (!n.error.empty()) {
        err << "caliper: " << n.error << "\n";
        return 2;
    }
    std::error_code ec;
    const fs::path dir = fs::absolute(
        cl.operands.size() > 1 ? fs::path(cl.operands[1]) : fs::path(n.stem), ec)
        .lexically_normal();
    if (fs::exists(dir, ec) || fs::is_symlink(dir, ec)) {
        err << "caliper: " << dir.string() << " already exists; nothing written\n";
        return 1;
    }
    fs::create_directories(dir / "tests", ec);
    if (ec) {
        err << "caliper: cannot create " << dir.string() << ": " << ec.message() << "\n";
        return 1;
    }
    std::string upper_stem = n.stem;
    for (char& c : upper_stem) c = (char)std::toupper((unsigned char)c);
    // A known SDK version becomes the find_package() floor; "<version> " keeps
    // the template's spacing when it is there and when it is not.
    const std::string sdk = ctx.sdk_version.empty() ? "" : ctx.sdk_version + " ";
    auto fill = [&](std::string_view sv) {
        std::string t(sv);
        t = replace_all(t, "@ID@", n.id);
        t = replace_all(t, "@NAME@", n.display);
        t = replace_all(t, "@CLASS@", n.class_name);
        t = replace_all(t, "@UPPER_STEM@", upper_stem);
        t = replace_all(t, "@STEM@", n.stem);
        t = replace_all(t, "@EPOCH@", std::to_string(ctx.caps.abi_epoch));
        t = replace_all(t, "@HOST_VERSION@", ctx.caps.version);
        t = replace_all(t, "@SDK_VERSION@", sdk);
        return t;
    };
    const std::pair<std::string, std::string_view> files[] = {
        {"CMakeLists.txt", new_template_cmake()},
        {n.stem + ".caliper.toml", new_template_manifest()},
        {n.stem + ".cpp", new_template_source()},
        {"tests/test_" + n.stem + ".cpp", new_template_test()},
    };
    for (const auto& [name, text] : files) {
        if (!cli_detail::write_file(dir / name, fill(text))) {
            err << "caliper: cannot write " << (dir / name).string() << "\n";
            return 1;
        }
    }
    out << "created " << dir.string() << " for instrument " << n.id << "\n";
    for (const auto& [name, text] : files) out << "  " << name << "\n";
    return 0;
}

// ---- caliper info ----------------------------------------------------------
int run_info(const CommandLine&, const CliContext& ctx, std::ostream& out,
                    std::ostream&) {
    out << "version " << CALIPER_VERSION_PRODUCT << "\n";
    out << "host " << ctx.caps.version << "\n";
    out << "abi_epoch " << ctx.caps.abi_epoch << "\n";
    out << "sdk " << (ctx.sdk_version.empty() ? "unknown" : ctx.sdk_version) << "\n";
    out << "libtorch "
        << (ctx.caps.torch_version.empty() ? "none" : ctx.caps.torch_version) << "\n";
    out << "ui_stack "
        << (ctx.caps.ui_stack_hash.empty() ? "none" : ctx.caps.ui_stack_hash) << "\n";
    for (const std::string& id : ctx.caps.services) out << "service " << id << "\n";
    return 0;
}

// ---- the same data as JSON (Caliper API v0) ----------------------------------

// What `caliper info` prints, as a JSON object: {"version", "host", "abi_epoch",
// "sdk", "libtorch", "ui_stack", "services"}, with null for what is unknown or
// absent. "version" is the Caliper version; "host" is the host compatibility
// version that a manifest's min_host checks.
std::string info_json(const CliContext& ctx) {
    using caliper_net::Json;
    auto or_null = [](const std::string& s) { return s.empty() ? Json() : Json(s); };
    Json j = Json::object();
    j.set("version", CALIPER_VERSION_PRODUCT);
    j.set("host", ctx.caps.version);
    j.set("abi_epoch", (int64_t)ctx.caps.abi_epoch);
    j.set("sdk", or_null(ctx.sdk_version));
    j.set("libtorch", or_null(ctx.caps.torch_version));
    j.set("ui_stack", or_null(ctx.caps.ui_stack_hash));
    Json services = Json::array();
    for (const std::string& id : ctx.caps.services) services.push(id);
    j.set("services", std::move(services));
    return j.dump();
}

// What `caliper list` prints for the instruments of `L`, in its order, as a JSON
// object {"instruments": [{"status", "id", "version", "kind", "folder", "reason"}]}:
// the status word, the version ("" when the manifest has none), the kind
// ("library" or "blueprint") and the reason that list prints under the id ("" for
// a READY instrument).
std::string instruments_json(const InstrumentLoader& L) {
    using caliper_net::Json;
    Json list = Json::array();
    for (int i : cli_detail::list_order(L)) {
        const InstrumentEntry& a = L.at(i);
        Json e = Json::object();
        e.set("status", a.status == InstrumentStatus::Active && a.process && a.process->waiting()
                            ? "PENDING" : instrument_status_word(a.status));
        e.set("id", cli_detail::list_id(a));
        e.set("version", a.manifest.version);
        e.set("kind", instrument_kind_word(a.manifest.kind));
        e.set("folder", a.folder);
        e.set("reason", a.status == InstrumentStatus::Ready ? std::string() : a.status_text);
        list.push(std::move(e));
    }
    Json j = Json::object();
    j.set("instruments", std::move(list));
    return j.dump();
}

// ---- caliper serve -----------------------------------------------------------
namespace cli_detail {
// The hub that SIGINT and SIGTERM stop. Hub::stop() is async-signal-safe.
std::atomic<caliper_net::Hub*>& serving_hub() {
    static std::atomic<caliper_net::Hub*> hub{nullptr};
    return hub;
}
static_assert(std::atomic<caliper_net::Hub*>::is_always_lock_free, "a signal handler reads the hub");
extern "C" void caliper_serve_on_signal(int) {
    // Hub::stop() sends a byte, and a refused send changes the errno of the interrupted code.
    const int error = errno;
    if (caliper_net::Hub* h = serving_hub().load()) h->stop();
    errno = error;
}

} // namespace cli_detail

// Runs the hub until SIGINT or SIGTERM. Prints the viewer link and the
// producer address, writes the hub file (0600) for producers on this machine
// and removes it on the way out. Other tools can read the output. Thus the
// printed link has a token of its own, which gives the right to watch only.
// The full token is in the hub file and in the file of --token-file.
int run_serve(const CommandLine& cl, const CliContext& ctx, std::ostream& out,
                     std::ostream& err) {
    caliper_net::HubOptions o;
    o.port = (uint16_t)(cl.port >= 0 ? cl.port : kDefaultHubPort);
    o.allow_control = cl.allow_control;
    o.assets_dir = cl.assets_dir;
    o.software_version = ctx.caps.version;
    std::string watch;   // the token of the printed link, "" with --token-file, which prints none
    if (!cl.token_file.empty()) {
        std::string why;
        if (!caliper_net::read_token_file(cl.token_file, &o.token, &why)) {
            err << "caliper: " << why << "\n";
            return 1;
        }
    } else {
        o.token = caliper_net::random_token();
        watch = caliper_net::random_token();
        o.stream_access = [full = o.token, watch](const std::string& t) {
            using Access = caliper_net::HubOptions::StreamAccess;
            // Both are compared, in constant time each, whichever matches.
            const bool is_full = caliper_net::wire::token_equal(t, full);
            const bool is_watch = caliper_net::wire::token_equal(t, watch);
            return is_full ? Access::kFull : is_watch ? Access::kWatch : Access::kRefused;
        };
    }
    o.log = [&out](const std::string& line) { out << line << std::endl; };
    caliper_net::Hub hub(o);
    std::string why;
    if (!hub.listen(&why)) {
        err << "caliper: " << why << "\n";
        if (cl.port < 0)
            err << "caliper: is another hub running? Choose a port with --port, or --port 0 "
                   "for any free port\n";
        return 1;
    }
    // The signals stop the hub from before its file exists until the file is gone. A reader can answer
    // the last line below at once, and a stop before run() ends run() at its start.
    cli_detail::serving_hub().store(&hub);
    const auto old_int = caliper::platform::set_signal_handler(SIGINT, cli_detail::caliper_serve_on_signal);
    const auto old_term = caliper::platform::set_signal_handler(SIGTERM, cli_detail::caliper_serve_on_signal);
    std::string hub_text;
    if (!ctx.hub_file.empty()) {
        const long pid = caliper::platform::process_id();
        hub_text = caliper_net::hub_file_text(hub.port(), hub.token(), pid);
        if (!caliper_net::write_hub_file(ctx.hub_file, hub_text, &why)) {
            // Without a token file, the full token is then in no place that a producer can read.
            if (watch.empty()) err << "caliper: " << why << "; producers must be given the hub's address\n";
            else err << "caliper: " << why << ". No producer can connect without the hub file. "
                        "Start the hub with --token-file <file>.\n";
            hub_text.clear();
        }
    }
    // A token goes to standard output only when the person gave no file for it.
    out << "viewers   http://127.0.0.1:" << hub.port() << "/";
    if (!watch.empty()) out << "?" CALIPER_NET_TOKEN_PARAM "=" << watch << "\n";
    else if (!hub_text.empty()) out << " (the link is url in " << ctx.hub_file << ")\n";
    else out << " (the token is in " << cl.token_file << ")\n";
    out << "producers " << hub.stream_url();
    if (!hub_text.empty()) out << " (address and token in " << ctx.hub_file << ")";
    out << "\n";
    if (!cl.assets_dir.empty()) out << "serving the viewer page from " << cl.assets_dir << "\n";
    // The line names the place of the full token, because only a viewer with that token can control.
    if (!cl.allow_control) out << "controls are not forwarded; start with --allow-control to allow them\n";
    else if (!hub_text.empty()) out << "controls from the link in " << ctx.hub_file << " are forwarded to the scripts (--allow-control)\n";
    else if (watch.empty()) out << "controls from a link with the token in " << cl.token_file << " are forwarded to the scripts (--allow-control)\n";
    else out << "controls are not forwarded, because no hub file holds the link that can control\n";
    out << "stop with Ctrl-C" << std::endl;

    hub.run();
    if (!hub_text.empty()) caliper_net::remove_hub_file(ctx.hub_file, hub_text);
    caliper::platform::restore_signal_action(old_int);
    caliper::platform::restore_signal_action(old_term);
    cli_detail::serving_hub().store(nullptr);
    out << "hub stopped" << std::endl;
    return 0;
}

int run_subcommand(const CommandLine& cl, const CliContext& ctx,
                          std::ostream& out, std::ostream& err) {
    using C = CommandLine::Command;
    switch (cl.command) {
#ifdef CALIPER_WITH_BUILDER
        case C::Session: return run_command(cl, ctx, out, err);
#endif
        case C::List: return run_list(cl, ctx, out, err);
        case C::Check: return run_check(cl, ctx, out, err);
        case C::Install: return run_install(cl, ctx, out, err);
        case C::New: return run_new(cl, ctx, out, err);
        case C::Build: return run_build(cl, ctx, out, err);
        case C::Info: return run_info(cl, ctx, out, err);
        case C::Serve: return run_serve(cl, ctx, out, err);
        case C::Setup: return run_setup(cl, ctx, out, err);
        case C::Demo: return run_demo(cl, ctx, out, err);
        default: return 2;
    }
}

} // namespace caliper_host
