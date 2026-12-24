#include "cli/tests/demo_support.h"
#include "support/scoped_env.h"

TEST_CASE("cli demo: installed instrument launch metadata comes from the registry") {
    std::vector<caliper_host::DemoSpec> catalog;
    std::string error;
    REQUIRE_MESSAGE(caliper_host::load_demo_catalog(&catalog, nullptr, &error), error);
    const auto* sd = caliper_host::find_demo_by_id(catalog, "stable-diffusion");
    REQUIRE(sd);
    CHECK(sd->default_instrument == "unet");
    REQUIRE(sd->runs.size() == 2);
    CHECK(sd->runs[0].instruments == std::vector<std::string>{"unet", "word_attribution"});
    CHECK(sd->runs[0].script == "scripts/capture.py");
    CHECK(sd->runs[0].args == std::vector<std::string>{"--with-daam", "--no-export"});
    CHECK(sd->runs[1].id == "finetune-1");
    CHECK(sd->runs[1].args == std::vector<std::string>{"--steps", "200", "--sample-every", "50"});
    for (const auto& demo : catalog) {
        for (const auto& run : demo.runs) {
            CHECK(run.fork_id.empty());
            CHECK(run.fork_step == 0);
            CHECK(run.fork_params_json == "{}");
        }
    }
    const auto* circuit = caliper_host::find_demo_by_id(catalog, "circuit-trace");
    REQUIRE(circuit);
    CHECK(circuit->runs.empty());
    CHECK_FALSE(circuit->launch_unavailable.empty());
}

TEST_CASE("cli demo: parses demo subcommands, flags, errors, usage, and Windows refusal") {
    const auto bare = parse({"demo"});
    CHECK(bare.error.empty());
    CHECK(bare.command == Command::Demo);
    CHECK(bare.operands.empty());
    CHECK_FALSE(bare.demo_json);
    CHECK_FALSE(bare.demo_accept_license);
    CHECK_FALSE(bare.demo_no_models);

    const auto listed = parse({"demo", "list", "--json"});
    CHECK(listed.error.empty());
    CHECK(listed.command == Command::Demo);
    CHECK(listed.operands == std::vector<std::string>{"list"});
    CHECK(listed.demo_json);

    const auto bare_json = parse({"demo", "--json"});
    CHECK(bare_json.error.empty());
    CHECK(bare_json.command == Command::Demo);
    CHECK(bare_json.demo_json);

    const auto inst = parse({"demo", "install", "circuit-trace", "--accept-license", "--no-models", "--json"});
    CHECK(inst.error.empty());
    CHECK(inst.command == Command::Demo);
    CHECK(inst.operands == std::vector<std::string>{"install", "circuit-trace"});
    CHECK(inst.demo_accept_license);
    CHECK(inst.demo_no_models);
    CHECK(inst.demo_json);

    const auto upd_all = parse({"demo", "update"});
    CHECK(upd_all.error.empty());
    CHECK(upd_all.operands == std::vector<std::string>{"update"});

    const auto upd_one = parse({"demo", "update", "circuit-trace", "--accept-license"});
    CHECK(upd_one.error.empty());
    CHECK(upd_one.operands == std::vector<std::string>{"update", "circuit-trace"});
    CHECK(upd_one.demo_accept_license);

    const auto rem = parse({"demo", "remove", "circuit-trace", "--json"});
    CHECK(rem.error.empty());
    CHECK(rem.operands == std::vector<std::string>{"remove", "circuit-trace"});
    CHECK(rem.demo_json);

    CHECK(parse({"demo", "--help"}).command == Command::Help);

    CHECK(parse({"demo", "bogus"}).error ==
          "unknown demo action: bogus (expected list, install, update or remove)");
    CHECK(parse({"demo", "list", "extra"}).error == "demo list takes no operands");
    CHECK(parse({"demo", "install"}).error == "demo install takes one demo id");
    CHECK(parse({"demo", "install", "a", "b"}).error == "demo install takes one demo id");
    CHECK(parse({"demo", "update", "a", "b"}).error == "demo update takes at most one demo id");
    CHECK(parse({"demo", "remove"}).error == "demo remove takes one demo id");
    CHECK(parse({"demo", "remove", "a", "b"}).error == "demo remove takes one demo id");

    CHECK(parse({"demo", "list", "--accept-license"}).error ==
          "--accept-license applies only to demo install and demo update");
    CHECK(parse({"demo", "list", "--no-models"}).error ==
          "--no-models applies only to demo install and demo update");
    CHECK(parse({"demo", "remove", "x", "--accept-license"}).error ==
          "--accept-license applies only to demo install and demo update");
    CHECK(parse({"demo", "remove", "x", "--no-models"}).error ==
          "--no-models applies only to demo install and demo update");

    CHECK(parse({"demo", "--accept-license=1"}).error == "--accept-license takes no value");
    CHECK(parse({"demo", "--no-models=1"}).error == "--no-models takes no value");
    CHECK(parse({"info", "--accept-license"}).error == "--accept-license applies only to demo");
    CHECK(parse({"info", "--no-models"}).error == "--no-models applies only to demo");
    CHECK(parse({"info", "--json"}).error == "--json applies only to setup and demo");
    CHECK(parse({"demo", "--instruments", "/x"}).error ==
          "--instruments applies only to starting the app, dev, list and shot");
    CHECK(parse({"demo", "--workspace", "/w"}).error ==
          "--workspace applies only to starting the app, dev, shot and list");
    CHECK(parse({"demo", "--api"}).error == "--api applies only to starting the app, dev and shot");

    CHECK(std::string(usage_text()).find("caliper demo [list | install <id> | update [<id>] | remove <id>]") !=
          std::string::npos);

    const char* win_msg = windows_unavailable(bare);
    REQUIRE(win_msg != nullptr);
    CHECK(std::string(win_msg) == "caliper demo");
    CHECK(std::string(windows_unavailable(inst)) == "caliper demo");
}

TEST_CASE("cli demo: format_demo_size and catalog loading priority") {
    CHECK(format_demo_size(0, false) == "0 B");
    CHECK(format_demo_size(0, true) == "0 B");
    CHECK(format_demo_size(512, false) == "512 B");
    CHECK(format_demo_size(1500, false) == "1.5 KB");
    CHECK(format_demo_size(67000000ULL, false) == "67 MB");
    CHECK(format_demo_size(14500000000ULL, true) == "~14.5 GB");
    CHECK(format_demo_size(2000000000ULL, true) == "~2 GB");
    CHECK(format_demo_size(999999999ULL, false) == "1 GB");

    TempDir t("catalog-loader");
    std::vector<DemoSpec> demos;
    std::string source;
    std::string err;

    caliper_test::ScopedEnv env_cat(caliper_env::kDemoCatalog, nullptr);

    // 4. Compiled-in fallback when no override, env, or resource demos.json exists.
    REQUIRE_MESSAGE(load_demo_catalog(&demos, &source, &err, "", t.str("no-res")), err);
    CHECK(source == "built-in");
    REQUIRE(demos.size() == 3);
    REQUIRE(find_demo_by_id(demos, "mnist") != nullptr);
    REQUIRE(find_demo_by_id(demos, "ai.caliperapp.mnist") != nullptr);
    CHECK(find_demo_by_id(demos, "ai.caliperapp.mnist")->id == "mnist");
    REQUIRE(find_demo_by_id(demos, "circuit-trace") != nullptr);
    REQUIRE(find_demo_by_id(demos, "ai.caliperapp.circuit-trace") != nullptr);
    CHECK(find_demo_by_id(demos, "ai.caliperapp.circuit-trace")->id == "circuit-trace");
    REQUIRE(find_demo_by_id(demos, "stable-diffusion") != nullptr);
    REQUIRE(find_demo_by_id(demos, "ai.caliperapp.stable-diffusion") != nullptr);
    CHECK(find_demo_by_id(demos, "ai.caliperapp.stable-diffusion")->id == "stable-diffusion");
    CHECK(find_demo_by_id(demos, "nonexistent") == nullptr);

    // 3. <resources_dir>/demos.json overrides compiled-in catalog.
    const fs::path res_dir = t.path / "res";
    write_text(
        res_dir / "demos.json",
        "{\"schema_version\":1,\"demos\":[{\"id\":\"res-demo\",\"title\":\"Res Demo\",\"kind\":\"built in\"}]}");
    REQUIRE_MESSAGE(load_demo_catalog(&demos, &source, &err, "", res_dir.string()), err);
    CHECK(source == (res_dir / "demos.json").string());
    REQUIRE(demos.size() == 1);
    CHECK(demos[0].id == "res-demo");

    // 2. CALIPER_DEMO_CATALOG overrides resources demos.json.
    const fs::path env_json = t.path / "env_demos.json";
    write_text(
        env_json,
        "{\"schema_version\":1,\"demos\":[{\"id\":\"env-demo\",\"title\":\"Env Demo\",\"kind\":\"built in\"}]}");
    env_cat.set(env_json.string().c_str());
    REQUIRE_MESSAGE(load_demo_catalog(&demos, &source, &err, "", res_dir.string()), err);
    CHECK(source == env_json.string());
    REQUIRE(demos.size() == 1);
    CHECK(demos[0].id == "env-demo");

    // 1. Explicit override path overrides CALIPER_DEMO_CATALOG.
    const fs::path explicit_json = t.path / "explicit_demos.json";
    write_text(
        explicit_json,
        "{\"schema_version\":1,\"demos\":[{\"id\":\"explicit-demo\",\"title\":\"Explicit Demo\",\"kind\":\"built in\"}]}");
    REQUIRE_MESSAGE(load_demo_catalog(&demos, &source, &err, explicit_json.string(), res_dir.string()), err);
    CHECK(source == explicit_json.string());
    REQUIRE(demos.size() == 1);
    CHECK(demos[0].id == "explicit-demo");

    // Invalid catalog fails cleanly.
    const fs::path bad_json = t.path / "bad.json";
    write_text(bad_json, "{\"schema_version\":2,\"demos\":[]}");
    CHECK_FALSE(load_demo_catalog(&demos, &source, &err, bad_json.string(), ""));
    CHECK(err.find("schema_version 1") != std::string::npos);
}
