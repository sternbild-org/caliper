// DemoFolder owns a demo directory on the caller thread and reports failures to the error stream.
// The installer owns checkout and receipt updates.
#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>

namespace caliper_host {

struct DemoSpec;
struct DemoInstallOptions;

// One caller owns the paths and rollback until it records the installation.
// The catalog entry outlives the folder for the duration of the call.
class DemoFolder {
public:
    DemoFolder(const std::filesystem::path& runtime, const DemoSpec& spec);
    DemoFolder(const DemoFolder&) = delete;
    DemoFolder& operator=(const DemoFolder&) = delete;
    ~DemoFolder();

    const std::filesystem::path& path() const { return demo_dir; }
    bool exists() const;
    bool prepare_install(std::ostream& err);
    void keep_installation();
    bool prepare_update(std::ostream& err) const;
    int remove(const DemoInstallOptions& opts, std::ostream& out, std::ostream& err) const;

private:
    const DemoSpec& demo;
    std::filesystem::path runtime_path;
    std::filesystem::path demos_root;
    std::filesystem::path demo_dir;
    bool created_runtime_root = false;
    bool rollback = false;
};

// Removes an installed external demo from <runtime_dir>/demos/<id>/. Returns 0 on success.
int remove_demo(const std::string& id_or_example_id,
                const DemoInstallOptions& opts,
                std::ostream& out,
                std::ostream& err);

}  // namespace caliper_host
