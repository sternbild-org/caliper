// Demo downloads copy local model files and run the download helper for remote files.
#include "cli/demo_downloads.h"

#include "cli/demo_install.h"
#include "cli/platform/tools.h"

namespace caliper_host {

namespace fs = std::filesystem;

namespace {

bool all_downloads_eager(const DemoSpec& demo) {
    if (demo.downloads.empty()) return false;
    for (const DemoDownloadSpec& dl : demo.downloads) {
        if (dl.kind != "file" && dl.kind != "huggingface") return false;
    }
    return true;
}

}  // namespace

bool DemoDownloads::run(const DemoEnvironment& environment, const DemoInstallOptions& opts,
                        std::ostream& out, std::ostream& err) {
    if (!opts.no_models && !demo.downloads.empty()) {
        if (!transfer(environment, opts, out, err)) return false;
    }
    if (demo_cancelled(opts)) {
        err << kDemoErrorPrefix << "cancelled\n";
        return false;
    }
    if (!opts.no_models && all_downloads_eager(demo)) models_downloaded = true;
    return true;
}

bool DemoDownloads::transfer(const DemoEnvironment& environment, const DemoInstallOptions& opts,
                             std::ostream& out, std::ostream& err) {
    const fs::path repo_dir = demo_dir / "repo";
    const fs::path models_dir = demo_dir / "models";
    const auto uv_env = environment.variables();

    for (const DemoDownloadSpec& dl : demo.downloads) {
        if (demo_cancelled(opts)) {
            err << kDemoErrorPrefix << "cancelled\n";
            return false;
        }
        if (!is_safe_demo_subpath(dl.id)) {
            err << kDemoErrorPrefix << "invalid download id '" << dl.id << "' in demo '" << demo.id << "'\n";
            return false;
        }
        if (dl.kind == "diffusers" || dl.kind == "torchvision") {
            // Downloaded on first run into HF_HOME / TORCH_HOME under <demo_dir>/models/.
            continue;
        }
        emit_progress(opts, "Downloading " + (dl.title.empty() ? dl.id : dl.title) + "...");
        const fs::path dst = models_dir / dl.id;
        std::error_code ec;
        if (dl.kind == "file") {
            if (!is_safe_demo_subpath(dl.source_repo)) {
                err << kDemoErrorPrefix << "invalid file download path '" << dl.source_repo << "' in demo '"
                    << demo.id << "'\n";
                return false;
            }
            const fs::path src = repo_dir / dl.source_repo;
            if (!fs::exists(src, ec)) {
                err << kDemoErrorPrefix << "demo '" << demo.id << "' download file missing: " << src.string() << "\n";
                return false;
            }
            fs::create_directories(dst.parent_path(), ec);
            if (ec) {
                err << kDemoErrorPrefix << "could not create model directory " << dst.parent_path().string()
                    << ": " << ec.message() << "\n";
                return false;
            }
            if (fs::is_directory(src, ec)) {
                fs::remove_all(dst, ec);
                ec.clear();
                fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            } else {
                fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            }
            if (ec) {
                err << kDemoErrorPrefix << "could not copy model file " << src.string() << " to " << dst.string()
                    << ": " << ec.message() << "\n";
                return false;
            }
        } else if (dl.kind == "huggingface") {
            fs::create_directories(dst, ec);
            if (ec) {
                err << kDemoErrorPrefix << "could not create model directory " << dst.string() << ": "
                    << ec.message() << "\n";
                return false;
            }
            const std::string script = trim_output(std::string(kDemoDownloadCode));
            std::string captured;
            const int rc = tool_runner()->run_demo_tool(
                {environment.python().string(), "-c", script, dl.source_repo, dst.string()},
                repo_dir.string(),
                uv_env,
                {},
                opts,
                out,
                err,
                &captured);
            if (rc != 0) {
                if (demo_cancelled(opts)) return false;
                if (opts.json_output && !captured.empty()) err << captured;
                err << kDemoErrorPrefix << "failed to download Hugging Face repo '" << dl.source_repo
                    << "' for demo '" << demo.id << "'\n";
                return false;
            }
        } else {
            err << kDemoErrorPrefix << "unsupported download kind '" << dl.kind << "' in demo '" << demo.id << "'\n";
            return false;
        }
    }
    return true;
}

}  // namespace caliper_host
