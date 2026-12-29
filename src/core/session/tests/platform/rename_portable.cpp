// Recreates an incomplete instrument rename for session recovery tests.
#include "core/session/tests/session_files.h"
#include "core/session/tests/helpers.h"
using namespace caliper_builder;
namespace session_test {
void interrupt_rename(std::unique_ptr<Session>& session, const std::string& workspace,
                      const std::string& manifest, const std::string& blueprint) {
    const fs::path root = fs::path(workspace) / "instruments";
    // Recreate the same on-disk state using the actual published destination.
    ok(*session, "instrument.rename", {{"id", "first"}, {"to", "second"}});
    write_text((root / "first/first.caliper.toml").string(), manifest);
    write_text((root / "first/first.blueprint.toml").string(), blueprint);
}
}
