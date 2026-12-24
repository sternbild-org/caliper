#include "agent/mcp/tests/platform/links.h"

namespace fs = std::filesystem;
const char* make_resource_links(const fs::path& docs, const fs::path& sdk, const fs::path& outside) {
    fs::create_symlink(outside / "secret.md", docs / "escape.md");
    fs::create_directory_symlink(outside, docs / "linked");
    fs::create_symlink(docs / "index.md", docs / "alias.md");
    fs::create_symlink(docs / "notes.txt", docs / "notes.md");
    fs::create_symlink(outside / "secret.h", sdk / "include" / "escape.h");
    return "caliper://docs/alias.md";
}
