// Tests recovery when an instrument rename leaves the original folder in place.
#include "core/session/tests/session_files.h"
#include "core/session/tests/helpers.h"
#include <sys/stat.h>
using namespace caliper_builder;
namespace session_test {
void interrupt_rename(std::unique_ptr<Session>& session, const std::string& workspace,
                      const std::string&, const std::string&) {
    const fs::path root = fs::path(workspace) / "instruments";
    int changes = 0;
    std::string warning;
    SessionOptions options;
    options.on_instruments_changed = [&] { ++changes; };
    options.on_instrument_warning = [&](const std::string& message) { warning = message; };
    session.reset();
    session = open_session(workspace, std::move(options));
    // An immutable source stops the real rename at its second directory move.
    REQUIRE(::chflags((root / "first").c_str(), UF_IMMUTABLE) == 0);
    const auto result = invoke(*session, "instrument.rename", {{"id", "first"}, {"to", "second"}});
    REQUIRE(::chflags((root / "first").c_str(), 0) == 0);
    REQUIRE(result.error.code == "instrument.write_failed");
    CHECK(changes == 1);
    CHECK(warning.find("published second") != std::string::npos);
    CHECK(warning.find("could not remove first") != std::string::npos);
}
}
