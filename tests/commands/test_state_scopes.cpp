// The piece command checks literal writes against the open instrument before a draw.
#include "commands/piece_fixture.h"
#include "core/blueprint/state_scopes.gen.h"

TEST_CASE("piece.check accepts a matching state scope and locates each conflicting write") {
    using namespace caliper_builder::blueprint;
    auto check = [](const Blueprint& bp, const std::string& owner) {
        const std::string source = "--!strict\nreturn {draw = function(ctx: UiContext)\n"
                                   "    state.set('choice', 1, '" + owner + "')\nend}\n";
        const json piece = {{"name", "choice_panel"}, {"ui", json::object()}, {"files", {{"ui", source}}}};
        return with_library("piece.check", {{"piece", piece}}, bp, {}).result;
    };
    for (const auto& [scope, other] : {std::pair{kSessionScope, kWindowScope}, std::pair{kWindowScope, kQuestionScope},
                                      std::pair{kQuestionScope, kSessionScope}}) {
        const auto parsed = parse_toml(std::string("caliper_blueprint = 4\n[[state]]\nid = 'choice'\ntype = 'integer'\n") +
                                       kStateScopeKey + " = '" + scope + "'\n");
        REQUIRE(parsed.ok());
        CHECK(to_json(parsed.blueprint).at("state")[0].at(kStateScopeKey) == scope);
        CHECK(check(parsed.blueprint, scope).at("ok") == true);
        const auto refused = check(parsed.blueprint, other);
        REQUIRE(refused.at("ok") == false);
        REQUIRE_FALSE(refused.at("messages").empty());
        const auto& error = refused.at("messages").front();
        CHECK(error.at("code") == programs::kPieceBadBinding);
        CHECK(error.at("file") == "ui.luau");
        CHECK(error.at("line") == 3);  // The write follows the directive and the draw declaration.
        CHECK(error.at("message") == state_scope_refusal("choice", other, scope));
    }
}
