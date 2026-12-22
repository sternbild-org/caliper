#include "core/commands/tests/permission_fixture.h"
#include <core/commands/permissions.h>

#include <doctest/doctest.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace caliper_builder;
namespace permission_fixture {

void make_private(const std::string& path) {
    REQUIRE(::chmod(path.c_str(), 0600) == 0);
}

void check_saved_file(const std::string& path) {
    struct stat st {};
    REQUIRE(::stat(path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
}

TEST_CASE("a permissions file writable by another user grants nothing") {
    const std::string path = dir("other-writer") + "/agent-permissions.json";
    AgentPermissionsFile f;
    f.chat = AgentMode::accept_edits;
    f.mcp = AgentMode::allow_all;
    f.rules = {{"mcp", "loader.delete"}};
    AgentPermissionsRead r;
    // A file others may write grants nothing.
    REQUIRE(write_agent_permissions(path, f).ok());
    ::chmod(path.c_str(), 0666);
    r = read_agent_permissions(path);
    CHECK(r.file.rules.empty());
    CHECK(r.file.chat == AgentMode::ask);
    CHECK(r.problems.size() == 1);
}

TEST_CASE("saving permissions follows a relative link and keeps its destination private") {
    const fs::path root = dir("linked");
    const auto path = root / "agent-permissions.json";
    const auto target = root / "private.json";
    fs::create_symlink(target.filename(), path);
    AgentPermissionsFile f;
    f.chat = AgentMode::accept_edits;
    REQUIRE(write_agent_permissions(path.string(), f).ok());
    REQUIRE(fs::is_symlink(path));
    check_saved_file(target.string());
    CHECK(read_agent_permissions(target.string()).file.chat == AgentMode::accept_edits);
    f.chat = AgentMode::ask;
    REQUIRE(write_agent_permissions(path.string(), f).ok());
    CHECK(fs::is_symlink(path));
    CHECK(read_agent_permissions(path.string()).file.chat == AgentMode::ask);
}

TEST_CASE("owner and mode checks protect saved Allow all decisions") {
    const std::string path = dir("owner-only") + "/agent-permissions.json";
    AgentPermissionsRead r;
    // A clean file that others may write grants nothing.
    write(path, R"({"version": 1, "modes": {"chat": "allow_all", "mcp": "allow_all"}})");
    ::chmod(path.c_str(), 0620);
    r = read_agent_permissions(path);
    CHECK(r.file.chat == AgentMode::ask);
    CHECK(r.file.mcp == AgentMode::ask);
    // A clean file that another user owns grants nothing.
    write(path, R"({"version": 1, "modes": {"chat": "allow_all", "mcp": "allow_all"}})");
    ::chmod(path.c_str(), 0600);
    REQUIRE(read_agent_permissions(path).file.chat == AgentMode::allow_all);
    r = read_agent_permissions(path, static_cast<long>(::geteuid()) + 1);
    CHECK(r.file.chat == AgentMode::ask);
    CHECK(r.file.mcp == AgentMode::ask);
    CHECK(r.problems == std::vector<std::string>{"The agent permissions file belongs to another user, so it grants nothing."});
    // Saving over a file of another mode leaves it owner-only.
    ::chmod(path.c_str(), 0644);
    AgentPermissionsFile f;
    f.chat = AgentMode::allow_all;
    REQUIRE(write_agent_permissions(path, f).ok());
    struct stat st {};
    REQUIRE(::stat(path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
    CHECK(read_agent_permissions(path).file.chat == AgentMode::allow_all);
}

}  // namespace permission_fixture
