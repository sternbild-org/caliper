#include "core/session/tests/context_bundle_fixture.h"
TEST_CASE("the app and the sidecar derive the same scope for every kind of target") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("skipped: CALIPER_BUILDER_TEST_PYTHON names no interpreter for caliper-agent");
        return;
    }
    const std::string builder = CALIPER_TEST_SOURCE_ROOT;
    const std::string python_src = (fs::path(builder) / "sdk" / "python").string();
    const std::string code =
        "import json, sys\n"
        "sys.path.insert(0, sys.argv[2])\n"
        "from caliper.agent.tools import load_command_table\n"
        "from caliper.agent.inline_chat import ScopeRule\n"
        "commands = load_command_table(sys.argv[1] + '/src/core/commands/command_table.json')\n"
        "rule = ScopeRule.load(sys.argv[1] + '/src/core/commands/inline_chat_scopes.json')\n"
        "print(json.dumps({k + ('' if v else ':blind'): rule.scope(k, commands, vision=v)\n"
        "                  for k in sorted(rule.targets) for v in (True, False)}))\n";
    acp::SpawnOptions spawn;
    spawn.argv = {python, "-I", "-c", code, builder, python_src};
    spawn.env = {{"PYTHONDONTWRITEBYTECODE", "1"}, {"PYTHONPATH", python_src}};
    acp::RunLimits limits;
    limits.timeout_ms = -1;
    const acp::RunResult run = acp::run_process(spawn, limits);
    INFO(run.err);
    REQUIRE(run.error.ok());
    REQUIRE(run.status.success());
    const json python_scopes = json::parse(run.out, nullptr, false);
    REQUIRE(python_scopes.is_object());
    CHECK(python_scopes.size() == 10);
    for (const auto& item : python_scopes.items()) {
        const std::string key = item.key();
        const json& names = item.value();
        CAPTURE(key);
        const bool blind = key.find(":blind") != std::string::npos;
        const std::string k = key.substr(0, key.find(':'));
        CHECK(json(widget_tool_scope(command_table(), k, !blind)) == names);
    }
}
