// Edits in the dialog affect only its copy of the source.
#include "app/builder/builder_piece_dialog.h"

#include <doctest/doctest.h>

TEST_CASE("The piece dialog proposes a fork and replaces one file" * doctest::test_suite("components")) {
    caliper_host::BuilderPieceDialog dialog;
    dialog.select({{"name", "Plot"}});
    dialog.propose_fork();
    CHECK(std::string(dialog.fork_name().data()) == "Plot_copy");
    const nlohmann::json source = {{"files", {{"ui", "first"}, {"main", "second"}}}};
    dialog.set_source(source);
    dialog.replace_file("ui", "edited");
    CHECK(dialog.source().at("files").at("ui") == "edited");
    CHECK(dialog.source().at("files").at("main") == "second");
    CHECK(source.at("files").at("ui") == "first");
}
