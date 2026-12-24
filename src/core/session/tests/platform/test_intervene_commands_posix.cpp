#include "core/session/tests/intervene_commands_fixture.h"

TEST_CASE("interventions: intervene.points and intervene.list read the script's state in the table's form") {
    auto s = open_session(fresh_dir("intervene_read") + "/workspace");
    FakeRun fake = training();
    s->set_run_control(&fake);

    const json all = ok(*s, "intervene.points");
    CHECK(all["step"] == 1200);
    REQUIRE(all["points"].size() == 5);
    CHECK(all["points"][0] == json{{"point", "blocks.0.attn"},
                                   {"kind", "module"},
                                   {"module", "blocks.0.attn"},
                                   {"head", nullptr},
                                   {"type", "Linear"},
                                   {"shape", {8, 64, 128}}});
    CHECK(all["points"][2] == json{{"point", "blocks.0.attn#1"},
                                   {"kind", "head"},
                                   {"module", "blocks.0.attn"},
                                   {"head", 1},
                                   {"type", "Attention"},
                                   {"shape", nullptr}});
    const json some = ok(*s, "intervene.points", {{"match", "blocks.*#?"}});
    CHECK(some["points"].size() == 2);
    CHECK(ok(*s, "intervene.points", {{"match", "*.mlp"}})["points"].size() == 1);
    CHECK(ok(*s, "intervene.points", {{"match", "nothing*"}})["points"].empty());

    const json list = ok(*s, "intervene.list", json::object(), CommandOrigin::mcp);   // a read
    REQUIRE(list["interventions"].size() == 2);
    CHECK(list["interventions"][0] == json{{"point", "blocks.0.attn#1"},
                                           {"op", "ablate"},
                                           {"from_step", nullptr},
                                           {"until_step", nullptr},
                                           {"since_step", 1201},
                                           {"state", "active"}});
    CHECK(list["interventions"][1]["state"] == "ended");

    // Without a script, or a script without interventions.
    fake.run.attached = false;
    CHECK(err(*s, "intervene.points") == kRunNotAttached);
    fake.run.attached = true;
    fake.supported = false;
    CHECK(err(*s, "intervene.list") == kInterveneNotSupported);
    CHECK(err(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}}) == kInterveneNotSupported);
    CHECK(fake.sets.empty());
    s->set_run_control(nullptr);
}

TEST_CASE("interventions: intervene.set checks the op, the point and the range, and says it is pending") {
    auto s = open_session(fresh_dir("intervene_set") + "/workspace");
    FakeRun fake = training();
    s->set_run_control(&fake);

    const json r = ok(*s, "intervene.set", {{"point", "blocks.0.attn#0"}, {"op", "ablate"}});
    CHECK(r == json{{"point", "blocks.0.attn#0"}, {"op", "ablate"}, {"pending", true}});
    REQUIRE(fake.sets.size() == 1);
    CHECK(fake.sets[0].point == "blocks.0.attn#0");
    CHECK(fake.sets[0].op == "ablate");
    CHECK_FALSE(fake.sets[0].from_step);
    CHECK_FALSE(fake.sets[0].until_step);

    ok(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}, {"from_step", 1300}, {"until_step", 1400}});
    REQUIRE(fake.sets.size() == 2);
    CHECK(fake.sets[1].from_step == 1300);
    CHECK(fake.sets[1].until_step == 1400);

    for (const char* op : {"steer"})
        CHECK(err(*s, "intervene.set", {{"point", "head"}, {"op", op}}) == kInterveneOpReserved);
    CHECK(err(*s, "intervene.set", {{"point", "blocks.9"}, {"op", "ablate"}}) == kInterveneUnknownPoint);
    CHECK(err(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}, {"from_step", 1500}, {"until_step", 1500}}) ==
          kInterveneBadRange);
    CHECK(err(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}, {"until_step", 1201}}) == kInterveneBadRange);
    CHECK(fake.sets.size() == 2);

    // Before the script lists its points, the script decides.
    fake.pts.clear();
    ok(*s, "intervene.set", {{"point", "blocks.9"}, {"op", "ablate"}});
    CHECK(fake.sets.size() == 3);

    // A connection without control, and a refusal of the run control.
    fake.run.control = false;
    fake.run.why_not = "The hub does not forward controls.";
    const CommandResult no = invoke(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}});
    CHECK(no.error.code == kRunControlNotAllowed);
    CHECK(no.error.message == "The hub does not forward controls.");
    fake.run.control = true;
    fake.answer = Error(kRunRefused, "too many controls wait to be sent");
    CHECK(err(*s, "intervene.set", {{"point", "head"}, {"op", "ablate"}}) == kRunRefused);
    s->set_run_control(nullptr);
}

TEST_CASE("interventions: intervene.clear names the points it clears, one or all") {
    auto s = open_session(fresh_dir("intervene_clear") + "/workspace");
    FakeRun fake = training();
    s->set_run_control(&fake);

    CHECK(ok(*s, "intervene.clear", {{"point", "blocks.0.attn#1"}}) ==
          json{{"cleared", {"blocks.0.attn#1"}}, {"pending", true}});
    CHECK(ok(*s, "intervene.clear", {{"point", "blocks.0.mlp"}})["cleared"].empty());
    // an ended intervention is not cleared again
    CHECK(ok(*s, "intervene.clear", {{"all", true}})["cleared"] == json{"blocks.0.attn#1"});
    CHECK(fake.clears == std::vector<std::string>{"blocks.0.attn#1", "blocks.0.mlp", ""});

    CHECK(err(*s, "intervene.clear") == "command.invalid_args");
    CHECK(err(*s, "intervene.clear", {{"point", "head"}, {"all", true}}) == "command.invalid_args");
    CHECK(err(*s, "intervene.clear", {{"point", "blocks.9"}}) == kInterveneUnknownPoint);
    CHECK(fake.clears.size() == 3);
    s->set_run_control(nullptr);
}

TEST_CASE("interventions: the effect run asks an agent, with a rule key for one point") {
    auto s = open_session(fresh_dir("intervene_policy") + "/workspace");
    FakeRun fake = training();
    s->set_run_control(&fake);
    const json args{{"point", "blocks.0.attn#0"}, {"op", "ablate"}};
    CHECK(err(*s, "intervene.set", args, CommandOrigin::mcp) == "command.needs_approval");
    CHECK(err(*s, "intervene.clear", {{"all", true}}, CommandOrigin::agent) == "command.needs_approval");
    CHECK(fake.sets.empty());
    CHECK(fake.clears.empty());
    // the reads run for an agent
    ok(*s, "intervene.points", json::object(), CommandOrigin::agent);
    ok(*s, "intervene.list", json::object(), CommandOrigin::mcp);

    CommandInvocation inv;
    inv.name = "intervene.set";
    inv.args = args;
    CHECK(permission_rule_key(inv) == "intervene.set:blocks.0.attn#0");
    s->set_run_control(nullptr);
}
