#include "blueprint_links.h"
#include "../../support/blueprint_instrument_fixture.h"
#include <fstream>

namespace caliper_test {
namespace fs = std::filesystem;
void linked_instrument(const fs::path& temp, const fs::path& user) {
    // A folder that is a link is not followed.
    write_blueprint_instrument(temp / "elsewhere", "linked", "local.linked", "0.1.0");
    fs::create_directory_symlink(temp / "elsewhere", user / "linked");
}

std::vector<std::string> linked_blueprints(const fs::path& temp, const fs::path& dir) {
    write_blueprint_instrument(dir / "out", "out", "local.out", "0.1.0", nullptr);
    fs::create_symlink(temp / "outside.blueprint.toml", dir / "out" / "out.blueprint.toml");
    write_blueprint_instrument(dir / "in", "in", "local.in", "0.1.0", nullptr);
    std::ofstream(dir / "in" / "real.toml") << kValidBlueprint;
    fs::create_symlink("real.toml", dir / "in" / "in.blueprint.toml");
    return {"out", "in"};
}
}
