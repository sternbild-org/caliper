// The demo command selects an action and supplies the options for one call.
#include "cli/cli_demo.h"

#include "cli/cli.h"
#include "cli/demo_folder.h"
#include "cli/demo_install.h"
#include "cli/demo_report.h"
#include "cli/demo_status.h"
#include "cli/platform/tools.h"

#include <ostream>
#include <string>

namespace caliper_host {

namespace {

DemoInstallOptions demo_options(const CommandLine& cl, const CliContext& ctx) {
    DemoInstallOptions opts;
    opts.accept_license = cl.demo_accept_license;
    opts.no_models = cl.demo_no_models;
    opts.json_output = cl.demo_json;
    opts.override_runtime_dir = ctx.setup_runtime_dir;
    opts.override_catalog_path = ctx.demo_catalog_path;
    opts.exe_dir = ctx.exe_dir;
    opts.host_version = ctx.caps.version;
    opts.input = ctx.input;
    opts.input_is_tty = ctx.input_is_tty;
    return opts;
}

}  // namespace

int run_demo(const CommandLine& cl, const CliContext& ctx, std::ostream& out, std::ostream& err) {
    const std::string action = cl.operands.empty() ? std::string("list") : cl.operands[0];
    if (action != "remove" && !require_tools("caliper demo", err)) return 1;

    if (action == "list") {
        std::string probe_err;
        const DemoCatalogState state =
            probe_demos(ctx.setup_runtime_dir, ctx.demo_catalog_path, nullptr, &probe_err);
        if (!probe_err.empty()) {
            err << "caliper: " << probe_err << "\n";
            return 1;
        }
        return write_demo_report(state, cl.demo_json, out);
    }

    const auto opts = demo_options(cl, ctx);
    if (action == "install") {
        return install_demo(cl.operands[1], opts, out, err);
    }
    if (action == "update") {
        const std::string target = cl.operands.size() > 1 ? cl.operands[1] : std::string();
        return update_demos(target, opts, out, err);
    }
    if (action == "remove") {
        return remove_demo(cl.operands[1], opts, out, err);
    }

    err << "caliper: unknown demo action: " << action << "\n";
    return 2;
}

}  // namespace caliper_host
