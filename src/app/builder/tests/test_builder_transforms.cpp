// The pane and the command registry edit a real source on the session thread.
// Compare the saved transforms with the canonical JSON of the input.
#include "app/builder/builder_pane.h"
#include "blueprint_test_workspace.h"

using namespace caliper_host;
namespace cb = caliper_builder;
using nlohmann::json;

TEST_CASE("A slice index edit preserves the state reference and extension of its sibling") {
    const auto dir = blueprint_test::fresh_dir("sibling-slice");
    const auto tensor = dir + "/attn.safetensors";
    blueprint_test::write_safetensors_f32(tensor, "weights", {2, 2, 2}, std::vector<float>(8));
    auto opened = cb::Session::open(caliper_ui::luau_checks(), dir + "/workspace", {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    auto& session = *opened.session;
    blueprint_test::ok(session, "data.import", {{"paths", {tensor}}, {"run", true}});
    blueprint_test::ok(session, "blueprint.new");
    blueprint_test::ok(session, "blueprint.set_text", {{"text", R"(
caliper_blueprint = 4
[[state]]
id = "idx"
type = "integer"
default = 0
min = 0
max = 1
[[source]]
id = "weights"
catalog = "tensor:attn/weights"
[[source.transform]]
op = "slice"
axis = 0
index = { state = "idx" }
x = { vendor = "keep" }
[[source.transform]]
op = "slice"
axis = 0
index = 0
)"}});
    BuilderPane pane(std::make_unique<SessionBuilderPort>(session));
    const auto transforms = [&] {
        const auto open = pane.port().open_blueprint();
        REQUIRE(open);
        const auto* source = open->blueprint.find_source("weights");
        REQUIRE(source);
        return cb::blueprint::to_json(*source).at("transform");
    };
    const json before = transforms();
    REQUIRE(before.size() == 2);
    REQUIRE(before[0].at("index").at("state") == "idx");
    REQUIRE(before[0].at("x").at("vendor") == "keep");
    SUBCASE("Properties") {
        pane.focus_source("blueprint:weights");
        REQUIRE_MESSAGE(pane.set_slice_index(1, 1), pane.error().message);
    }
    SUBCASE("Canonical source patch") {
        auto patch = before;
        patch[1]["index"] = 1;
        cb::CommandInvocation edit;
        edit.origin = cb::CommandOrigin::builder;
        edit.name = "source.patch";
        edit.args = {{"id", "weights"}, {"patch", {{"transform", patch}}}};
        INFO(edit.args.dump());
        const auto response = session.invoke(std::move(edit));
        REQUIRE_MESSAGE(response.ok, response.error.code << " " << response.error.where << " " << response.error.message);
    }
    const json after = transforms();
    REQUIRE(after.size() == 2);
    REQUIRE(after[1].at("index") == 1);
    INFO("before " << before[0].dump() << " after " << after[0].dump());
    CHECK(after[0] == before[0]);
}
