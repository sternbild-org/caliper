#include <agent/acp/acp_client.h>
#include <agent/acp/agents.h>
#include <core/platform/subprocess.h>

#include <doctest/doctest.h>

using namespace caliper_builder::acp;

TEST_CASE("spawning is refused on Windows with a clear error") {
    caliper_builder::Error e;
    SpawnOptions so;
    so.argv = {"cmd.exe"};
    CHECK(Process::spawn(so, &e) == nullptr);
    CHECK(e.code == "process.unsupported");
    CHECK(make_pipe_channel_pair().error.code == "process.unsupported");
}
