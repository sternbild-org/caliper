// The end of a host program that never calls caliper_core_shutdown (core_exit_host.cpp).
#include <doctest/doctest.h>

#include "../support/test_temp.h"
#include "core/platform/child_process.h"
#include "core/stores/artifact_store.h"
#include "core/stores/data_store.h"
#include "core/stores/metrics_store.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

TEST_CASE("embed/exit: a program that ends with a live core keeps its exit code and its stored rows") {
    const std::filesystem::path dir = caliper_test::unique_temp_path("core_exit");
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "points.csv") << "x,y\n1,2\n";

    caliper_runner::ChildSpec host;
    host.program = CALIPER_CORE_EXIT_HOST;
    host.args = {dir.string()};
    host.env = caliper_runner::current_environment();
    host.cwd = dir.string();
    host.output = (dir / "output.log").string();
    std::string error;
    auto child = caliper_runner::start_child(host, &error);
    REQUIRE_MESSAGE(child, error);
    std::int64_t code = 0;
    REQUIRE(child->wait(&code));
    // INFO reads its value only at a failure, thus the text is read here. The stream closes before the
    // folder goes away, because Windows does not remove a file that is open.
    std::string output;
    {
        std::ifstream file(host.output);
        output.assign(std::istreambuf_iterator<char>(file), {});
    }
    INFO(output);
    CHECK(code == 7);

    caliper_host::MetricsStore metrics;
    REQUIRE(metrics.open((dir / "metrics.duckdb").string()));
    const auto runs = metrics.runs();
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].name == "live core");
    CHECK(metrics.scalars(runs[0].id, "loss").size() == 1);
    metrics.close();

    caliper_host::ArtifactStore artifacts;
    REQUIRE(artifacts.open(dir.string()));
    CHECK(artifacts.exists("weights"));
    artifacts.close();

    caliper_host::DataStore data;
    REQUIRE(data.open((dir / "data.duckdb").string()));
    CHECK(data.exec("SELECT * FROM points"));
    data.close();
    std::filesystem::remove_all(dir);
}
