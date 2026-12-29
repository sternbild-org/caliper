#include "cli/tests/setup_support.h"
#include "cli/platform/tools.h"
#include "protocol/platform/process.h"

TEST_CASE("cli setup: parses setup subcommand, flags, operands and errors") {
    const auto bare = parse({"setup"});
    CHECK(bare.error.empty());
    CHECK(bare.command == Command::Setup);
    CHECK_FALSE(bare.setup_list);
    CHECK_FALSE(bare.setup_python);
    CHECK_FALSE(bare.setup_json);
    CHECK(bare.operands.empty());

    const auto listed = parse({"setup", "--list"});
    CHECK(listed.error.empty());
    CHECK(listed.command == Command::Setup);
    CHECK(listed.setup_list);
    CHECK_FALSE(listed.setup_json);
    CHECK_FALSE(listed.setup_python);

    const auto as_json = parse({"setup", "--json"});
    CHECK(as_json.error.empty());
    CHECK(as_json.command == Command::Setup);
    CHECK(as_json.setup_json);

    const auto list_json = parse({"setup", "--list", "--json"});
    CHECK(list_json.error.empty());
    CHECK(list_json.command == Command::Setup);
    CHECK(list_json.setup_list);
    CHECK(list_json.setup_json);

    const auto py = parse({"setup", "--python"});
    CHECK(py.error.empty());
    CHECK(py.command == Command::Setup);
    CHECK(py.setup_python);

    const auto feats = parse({"setup", "torch", "interp"});
    CHECK(feats.error.empty());
    CHECK(feats.command == Command::Setup);
    CHECK(feats.operands == std::vector<std::string>{"torch", "interp"});

    const auto all_feats = parse({"setup", "torch", "examples", "interp", "notebook"});
    CHECK(all_feats.error.empty());
    CHECK(all_feats.operands.size() == 4);

    CHECK(parse({"setup", "--help"}).command == Command::Help);

    CHECK(parse({"setup", "bogus"}).error ==
          "unknown feature: bogus (expected torch, examples, interp or notebook)");
    CHECK(parse({"setup", "torch", "unknown"}).error ==
          "unknown feature: unknown (expected torch, examples, interp or notebook)");

    CHECK_FALSE(parse({"setup", "--python", "torch"}).error.empty());
    CHECK_FALSE(parse({"setup", "--python", "--list"}).error.empty());
    CHECK_FALSE(parse({"setup", "--python", "--json"}).error.empty());
    CHECK_FALSE(parse({"setup", "--list", "torch"}).error.empty());
    CHECK_FALSE(parse({"setup", "--json", "torch"}).error.empty());

    CHECK(parse({"setup", "--list=1"}).error == "--list takes no value");
    CHECK(parse({"setup", "--python=1"}).error == "--python takes no value");
    CHECK(parse({"setup", "--json=1"}).error == "--json takes no value");

    CHECK(parse({"info", "--list"}).error == "--list applies only to setup");
    CHECK(parse({"info", "--python"}).error == "--python applies only to setup");
    CHECK(parse({"info", "--json"}).error == "--json applies only to setup and demo");

    CHECK(parse({"setup", "--instruments", "/x"}).error ==
          "--instruments applies only to starting the app, dev, list and shot");
    CHECK(parse({"setup", "--workspace", "/w"}).error ==
          "--workspace applies only to starting the app, dev, shot and list");
    CHECK(parse({"setup", "--api"}).error == "--api applies only to starting the app, dev and shot");

    const char* win_msg = windows_unavailable(bare);
    REQUIRE(win_msg != nullptr);
    CHECK(std::string(win_msg) == "caliper setup");
    CHECK(std::string(windows_unavailable(py)) == "caliper setup");
    CHECK(std::string(windows_unavailable(feats)) == "caliper setup");
}

// A form of the usage lists its options and operands, and square brackets mark the optional ones.
TEST_CASE("cli setup: the parser accepts exactly the command lines that the usage describes") {
    const std::vector<std::string> options = {"--list", "--python", "--json", "--remove"};
    using Words = std::set<std::string>;
    std::set<Words> described;
    std::istringstream usage(usage_text());
    for (std::string line; std::getline(usage, line);) {
        const std::string verb = "caliper setup";
        const auto at = line.find(verb);
        if (at == std::string::npos) continue;
        std::istringstream parts(line.substr(at + verb.size()));
        std::vector<Words> lines = {{}};
        for (std::string part; parts >> part;) {
            const bool optional = part.front() == '[';
            if (optional) part = part.substr(1, part.size() - 2);
            const std::string word = part == "<feature>..." ? "torch" : part;
            const std::vector<Words> without = lines;
            for (Words& words : lines) words.insert(word);
            if (optional) lines.insert(lines.end(), without.begin(), without.end());
        }
        described.insert(lines.begin(), lines.end());
    }
    REQUIRE_FALSE(described.empty());

    for (unsigned given = 0; given < 1u << options.size(); ++given) {
        for (const bool feature : {false, true}) {
            Words words;
            for (size_t i = 0; i < options.size(); ++i)
                if (given & 1u << i) words.insert(options[i]);
            if (feature) words.insert("torch");
            std::vector<const char*> args = {"setup"};
            std::string call = "setup";
            for (const std::string& word : words) {
                args.push_back(word.c_str());
                call += " " + word;
            }
            CAPTURE(call);
            CHECK(parse(args).error.empty() == (described.count(words) == 1));
        }
    }
}

TEST_CASE("cli setup: feature catalog lists torch, examples, interp and notebook") {
    const auto& features = setup_features();
    REQUIRE(features.size() == 4);

    CHECK(features[0].id == "torch");
    CHECK(features[0].title == "PyTorch");
    CHECK(features[0].probe_modules == std::vector<std::string>{"torch"});
    CHECK(features[0].pip_requirements == std::vector<std::string>{"torch>=2.15.0"});
    CHECK(features[0].uninstall_packages == std::vector<std::string>{"torch"});

    CHECK(features[1].id == "examples");
    CHECK(features[1].title == "Examples");
    CHECK(features[1].probe_modules == std::vector<std::string>{"torch", "torchvision", "caliper.finish"});
    CHECK(features[1].pip_requirements == std::vector<std::string>{"torch>=2.15.0", "torchvision"});
    CHECK(features[1].uninstall_packages == std::vector<std::string>{"torch", "torchvision"});

    CHECK(features[2].id == "interp");
    CHECK(features[2].title == "Interpretability");
    CHECK(features[2].probe_modules ==
          std::vector<std::string>{"torch", "transformers", "transformer_lens", "sae_lens", "nnsight",
                                   "circuit_tracer"});
    CHECK(features[2].pip_requirements.size() == 9);
    CHECK(features[2].pip_requirements.front() == "torch>=2.15.0");
    CHECK(std::find(features[2].pip_requirements.begin(), features[2].pip_requirements.end(), "sae-lens==6.56.5") !=
          features[2].pip_requirements.end());
    CHECK(features[2].pip_requirements.back().rfind("circuit-tracer @ git+https://", 0) == 0);
    CHECK(features[2].uninstall_packages ==
          std::vector<std::string>{"torch", "safetensors", "psutil", "datasets", "transformers",
                                   "transformer-lens", "sae-lens", "nnsight", "circuit-tracer"});

    CHECK(features[3].id == "notebook");
    CHECK(features[3].title == "Notebook Widgets");
    CHECK(features[3].probe_modules == std::vector<std::string>{"anywidget"});
    CHECK(features[3].pip_requirements == std::vector<std::string>{"anywidget"});
    CHECK(features[3].uninstall_packages == std::vector<std::string>{"anywidget"});
}

TEST_CASE("cli setup: build_feature_install_argv handles bundled wheels and raw requirements") {
    SetupEnvironmentState state;
    state.uv_exe = "/runtime/bin/uv";
    state.python_exe = "/runtime/venv/bin/python";
    state.bundled_wheel = "/runtime/wheels/caliper-0.1.0-py3-none-any.whl";

    const auto with_wheel = build_feature_install_argv(state, {"torch", "interp"});
    CHECK(with_wheel ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "install", "--python", "/runtime/venv/bin/python",
                                   "--compile-bytecode",
                                   "--reinstall-package", "caliper",
                                   "/runtime/wheels/caliper-0.1.0-py3-none-any.whl[torch,interp]"});

    const auto dedup_wheel = build_feature_install_argv(state, {"torch", "torch", "interp"});
    CHECK(dedup_wheel == with_wheel);

    state.bundled_wheel.clear();
    const auto without_wheel = build_feature_install_argv(state, {"torch", "examples"});
    CHECK(without_wheel ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "install", "--python", "/runtime/venv/bin/python",
                                   "--compile-bytecode",
                                   "torch>=2.15.0", "torchvision"});

    const auto notebook_only = build_feature_install_argv(state, {"notebook"});
    CHECK(notebook_only ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "install", "--python", "/runtime/venv/bin/python",
                                   "--compile-bytecode",
                                   "anywidget"});

    CHECK(build_feature_install_argv(state, {}).empty());
}

TEST_CASE("cli setup: find_setup_uv and find_bundled_wheel resolve files in order") {
    TempDir t("discovery");
    const auto uv_name = program_name("uv");
    const std::string sep(1, caliper::platform::path_list_separator());
    write_text(t.path / "path_a" / uv_name, "#!/bin/sh\n", false);
    write_text(t.path / "path_b" / uv_name, "#!/bin/sh\n", true);
    const std::string path_env = t.str("missing") + sep + t.str("path_a") + sep + t.str("path_b");

    // A Windows executable needs a file suffix. POSIX also checks the execute bit.
    const auto first_program = tool_runner() ? "path_b" : "path_a";
    CHECK(find_setup_uv(t.str("runtime"), path_env.c_str()) == (t.path / first_program / uv_name).string());
    write_text(t.path / "runtime" / "bin" / uv_name, "#!/bin/sh\n", true);
    CHECK(find_setup_uv(t.str("runtime"), path_env.c_str()) ==
          (t.path / "runtime" / "bin" / uv_name).string());
    CHECK(find_setup_uv(t.str("empty"), nullptr).empty());

    write_text(t.path / "runtime" / "wheels" / "caliper-0.1.0-py3-none-any.whl", "w1");
    write_text(t.path / "runtime" / "wheels" / "caliper-0.2.0-py3-none-any.whl", "w2");
    write_text(t.path / "runtime" / "wheels" / "other-9.9.9-py3-none-any.whl", "ignore");
    fs::create_directories(t.path / "runtime" / "wheels" / "caliper-9.9.9-dir.whl");
    CHECK(find_bundled_wheel("", t.str("runtime")) ==
          (t.path / "runtime" / "wheels" / "caliper-0.2.0-py3-none-any.whl").string());

    write_text(t.path / "resources" / "python" / "caliper-0.3.0-py3-none-any.whl", "w3");
    CHECK(find_bundled_wheel(t.str("resources"), t.str("runtime")) ==
          (t.path / "resources" / "python" / "caliper-0.3.0-py3-none-any.whl").string());
    CHECK(find_bundled_wheel(t.str("missing_res"), t.str("missing_rt")).empty());
}

TEST_CASE("cli setup: find_bundled_installer, install command builders, and change summaries") {
    TempDir t("installer");
    CHECK(find_bundled_installer("").empty());
    CHECK(find_bundled_installer(t.str("missing")).empty());

    fs::create_directories(t.path / "dir_case" / "install.sh");
    CHECK(find_bundled_installer(t.str("dir_case")).empty());

    write_text(t.path / "nonexec" / "install.sh", "#!/bin/sh\nexit 0\n", false);
    CHECK(find_bundled_installer(t.str("nonexec")).empty() == (tool_runner() != nullptr));

    const fs::path ok_installer = t.path / "res" / "install.sh";
    write_text(ok_installer, "#!/bin/sh\nexit 0\n", true);
    CHECK(find_bundled_installer(t.str("res")) == ok_installer.string());

    SetupEnvironmentState empty;
    CHECK(build_cli_install_argv(empty).empty());
    CHECK(build_runtime_install_argv(empty).empty());
    CHECK(cli_setup_change_summary(empty) ==
          "Links ~/.local/bin/caliper to this app and adds ~/.local/bin to PATH in ~/.zprofile.");
    CHECK(runtime_setup_change_summary(empty) ==
          "Creates a Python 3.12 environment in ~/Library/Application Support/Caliper/venv with Caliper Py and "
          "Caliper AI.");

    SetupEnvironmentState st;
    st.installer_script = ok_installer.string();
    st.home_dir = "/sample/home";
    st.cli_link_path = "/sample/home/.local/bin/caliper";
    st.profile_path = "/sample/home/.zprofile";
    st.runtime_dir = "/sample/home/Library/Application Support/Caliper";

    CHECK(build_cli_install_argv(st) ==
          std::vector<std::string>{"/bin/sh", ok_installer.string(), "--cli-only"});
    CHECK(build_runtime_install_argv(st) ==
          std::vector<std::string>{"/bin/sh", ok_installer.string(), "--runtime-only"});
    CHECK(cli_setup_change_summary(st) ==
          "Links ~/.local/bin/caliper to this app and adds ~/.local/bin to PATH in ~/.zprofile.");
    CHECK(runtime_setup_change_summary(st) ==
          "Creates a Python 3.12 environment in ~/Library/Application Support/Caliper/venv with Caliper Py and "
          "Caliper AI.");

    // Trailing slash on home_dir still shortens to ~, while sibling prefixes stay intact.
    st.home_dir = "/sample/home/";
    CHECK(cli_setup_change_summary(st) ==
          "Links ~/.local/bin/caliper to this app and adds ~/.local/bin to PATH in ~/.zprofile.");
    st.cli_link_path = "/sample/home2/.local/bin/caliper";
    CHECK(cli_setup_change_summary(st) ==
          "Links /sample/home2/.local/bin/caliper to this app and adds /sample/home2/.local/bin to PATH in "
          "~/.zprofile.");

    SetupEnvironmentState win_st;
    win_st.home_dir = "C:\\Users\\you";
    win_st.runtime_dir = win_st.home_dir + "\\AppData\\Roaming\\Caliper";
    CHECK(runtime_setup_change_summary(win_st) ==
          "Creates a Python 3.12 environment in ~\\AppData\\Roaming\\Caliper\\venv with Caliper Py and "
          "Caliper AI.");
}

TEST_CASE("cli setup: --remove parsing and build_feature_remove_argv preserve shared packages") {
    const auto rm_ex = parse({"setup", "--remove", "examples"});
    CHECK(rm_ex.error.empty());
    CHECK(rm_ex.command == Command::Setup);
    CHECK(rm_ex.setup_remove);
    CHECK(rm_ex.operands == std::vector<std::string>{"examples"});

    const auto rm_multi = parse({"setup", "--remove", "examples", "notebook"});
    CHECK(rm_multi.error.empty());
    CHECK(rm_multi.setup_remove);
    CHECK(rm_multi.operands == std::vector<std::string>{"examples", "notebook"});

    CHECK(parse({"setup", "--remove"}).error == "setup --remove needs at least one feature");
    CHECK(parse({"setup", "--remove", "--list", "examples"}).error ==
          "--remove cannot be combined with --list, --python or --json");
    CHECK(parse({"setup", "--remove", "--python", "examples"}).error ==
          "--remove cannot be combined with --list, --python or --json");
    CHECK(parse({"setup", "--remove", "--json", "examples"}).error ==
          "--remove cannot be combined with --list, --python or --json");
    CHECK(parse({"setup", "--remove", "bogus"}).error ==
          "unknown feature: bogus (expected torch, examples, interp or notebook)");
    CHECK(parse({"setup", "--remove=1"}).error == "--remove takes no value");
    CHECK(parse({"info", "--remove"}).error == "--remove applies only to setup");
    CHECK(std::string(usage_text()).find("caliper setup --remove <feature>...\n") != std::string::npos);
    CHECK(std::string(windows_unavailable(rm_ex)) == "caliper setup");

    SetupEnvironmentState state;
    state.uv_exe = "/runtime/bin/uv";
    state.python_exe = "/runtime/venv/bin/python";
    state.features = {
        {"torch", "PyTorch", "", true},
        {"examples", "Examples", "", true},
        {"interp", "Interpretability", "", false},
        {"notebook", "Notebook Widgets", "", true},
    };

    // Removing examples keeps torch because torch is installed.
    CHECK(build_feature_remove_argv(state, {"examples"}) ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "uninstall", "--python", "/runtime/venv/bin/python",
                                   "torchvision"});

    // Removing torch also removes all packages of torch-dependent features (examples and interp).
    CHECK(build_feature_remove_argv(state, {"torch"}) ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "uninstall", "--python", "/runtime/venv/bin/python",
                                   "torch", "torchvision", "safetensors", "psutil", "datasets", "transformers",
                                   "transformer-lens", "sae-lens", "nnsight", "circuit-tracer"});

    // Removing notebook only removes anywidget.
    CHECK(build_feature_remove_argv(state, {"notebook"}) ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "uninstall", "--python", "/runtime/venv/bin/python",
                                   "anywidget"});

    // Removing interp while torch is installed keeps torch and removes interp's other packages.
    state.features[2].installed = true;
    CHECK(build_feature_remove_argv(state, {"interp"}) ==
          std::vector<std::string>{"/runtime/bin/uv", "pip", "uninstall", "--python", "/runtime/venv/bin/python",
                                   "safetensors", "psutil", "datasets", "transformers", "transformer-lens",
                                   "sae-lens", "nnsight", "circuit-tracer"});

    CHECK(build_feature_remove_argv(state, {}).empty());
}
