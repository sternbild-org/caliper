// The installer runs each demo operation on the caller thread and reports a failure with a nonzero exit code.
// DemoFolder owns rollback and removal.
#pragma once

#include <iosfwd>
#include <string>

namespace caliper_host {

struct DemoInstallOptions;

// Settings removes this prefix from the installer's error before it displays the note.
inline constexpr char kDemoErrorPrefix[] = "caliper: ";

// Installs an external demo into <runtime_dir>/demos/<id>/. Returns 0 on success.
int install_demo(const std::string& id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err);

// Updates one external demo when `optional_id_or_example_id` is non-empty, or all
// installed demos with an available update when empty. Returns 0 on success.
int update_demos(const std::string& optional_id_or_example_id,
                 const DemoInstallOptions& opts,
                 std::ostream& out,
                 std::ostream& err);

}  // namespace caliper_host
