#include "app/builder/tests/runs_support.h"
#include "support/scoped_env.h"

TEST_CASE("runs panel: a changed interpreter target requires a fresh review") {
    caliper_test::ScopedEnv environment("CALIPER_RUN_PYTHON", nullptr);

    const std::string root = fresh_dir("panel-real-interpreter-race");
    const std::string ws = root + "/workspace";
    auto s = open_session(ws);
    write_text(fs::path(ws) / "train.py", "print('x')\n");

    const std::string marker_a = root + "/ran_a.txt";
    const std::string marker_b = root + "/ran_b.txt";
    const fs::path py_a = fs::path(root) / "py-a";
    const fs::path py_b = fs::path(root) / "py-b";
    write_text(py_a, "#!/bin/sh\necho \"$0\" > '" + marker_a + "'\n");
    write_text(py_b, "#!/bin/sh\necho \"$0\" > '" + marker_b + "'\n");
    fs::permissions(py_a, fs::perms::owner_all);
    fs::permissions(py_b, fs::perms::owner_all);

    const fs::path venv_bin = fs::path(s->workspace()) / ".venv" / "bin";
    fs::create_directories(venv_bin);
    const fs::path venv_py = venv_bin / "python";
    fs::create_symlink(py_a, venv_py);

    caliper_runner::ModelRunner::Options opts;
    opts.workspace = s->workspace();
    caliper_runner::ModelRunner runner(opts);
    s->set_model_runner(&runner);
    struct Guard {
        cb::Session& s;
        caliper_runner::ModelRunner& r;
        ~Guard() {
            s.set_model_runner(nullptr);
            r.shutdown();
        }
    } guard{*s, runner};

    RunsPanel panel;
    panel.frame(s.get(), &runner);
    panel.set_open(true);
    REQUIRE(panel.script() == "train.py");
    REQUIRE_MESSAGE(panel.review(), panel.problem());
    tick(*s, panel, &runner);
    REQUIRE_FALSE(panel.card().empty());
    CHECK(panel.card().find(venv_py.u8string()) != std::string::npos);

    // Select a different interpreter through the same virtual environment path.
    fs::remove(venv_py);
    fs::create_symlink(py_b, venv_py);
    REQUIRE(panel.approve());
    tick(*s, panel, &runner);
    CHECK_FALSE(fs::exists(marker_a));
    CHECK_FALSE(fs::exists(marker_b));
    CHECK(panel.busy());
    CHECK(panel.problem() == "The Python interpreter or the script changed before the run started. Review the updated card.");

    // A second change after the approval check must also refuse the start.
    s->registry().set_approval_check([&](const cb::CommandDescriptor&, const cb::CommandInvocation&) {
        fs::remove(venv_py);
        fs::create_symlink(py_a, venv_py);
        return true;
    });
    REQUIRE(panel.approve());
    tick(*s, panel, &runner);
    CHECK_FALSE(fs::exists(marker_a));
    CHECK_FALSE(fs::exists(marker_b));
    CHECK_FALSE(panel.busy());
    CHECK(panel.problem() == "The Python interpreter or the script changed before launch. Review the run again.");
    CHECK(runner.list().empty());
}
