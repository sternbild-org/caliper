#include "core/session/tests/session_fixture.h"

#include <core/commands/command.h>
#include <core/loaders/loader.h>
#include <core/loaders/store.h>

#include "platform/test_proc_posix.h"
#include "protocol/caliper_codes.gen.h"
#include "support/builder/loader_records.h"

#include <fcntl.h>
#include <functional>
#include <future>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

TEST_CASE("blueprint.open refuses a link outside the workspace") {
    Fixture f("blueprint-link");
    fs::create_symlink(f.outside, f.ws + "/link");
    write_text(f.outside + "/evil.blueprint.toml", "caliper_blueprint = 4\n");
    CHECK(err(*f.s, "blueprint.open", {{"path", "link/evil.blueprint.toml"}}) == "blueprint.path_refused");
}
TEST_CASE("saved instrument operations refuse a linked folder or manifest") {
    Fixture f("instrument-links");
    ok(*f.s, "blueprint.new", {{"title", "Local"}});
    ok(*f.s, "instrument.save", {{"id", "local"}});
    const fs::path folder = fs::path(f.ws) / "instruments/local";
    const fs::path external = fs::path(f.outside) / "original.toml";
    const auto text = read_text((folder / "local.caliper.toml").string());
    write_text(external.string(), text);
    fs::remove(folder / "local.caliper.toml");
    fs::create_symlink(external, folder / "local.caliper.toml");
    CHECK(err(*f.s, "instrument.save", {{"id", "local"}, {"overwrite", true}}) == "instrument.write_failed");
    CHECK(err(*f.s, "instrument.save", {{"id", "another"}}) == "instrument.write_failed");
    fs::remove(folder / "local.caliper.toml");
    fs::create_directory_symlink(f.outside, folder.parent_path() / "linked");
    CHECK(err(*f.s, "instrument.save", {{"id", "another"}}) == "instrument.write_failed");
    fs::remove(folder.parent_path() / "linked");
    write_text((folder / "local.caliper.toml").string(), text);
    fs::remove(folder.parent_path() / ".staging");  // The initial save used this empty staging folder.
    fs::create_directory_symlink(f.outside, folder.parent_path() / ".staging");
    CHECK(err(*f.s, "instrument.copy", {{"from", "local"}, {"id", "another"}}) == "instrument.write_failed");
    CHECK_FALSE(fs::exists(folder.parent_path() / "another"));
    CHECK(read_text(external.string()) == text);
}

namespace {

struct UpdateFd {
    int fd;
    ~UpdateFd() { close(); }
    void close() {
        if (fd >= 0) ::close(std::exchange(fd, -1));
    }
};

void check_held_python_update(const std::string& name, bool cancel) {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("Skipped: CALIPER_BUILDER_TEST_PYTHON is not set, so this case does not run Python.");
        return;
    }
    std::function<void()> task;
    Fixture f(name);
    const auto input = f.ws + "/data/in.bin";
    const auto recipe_file = f.ws + "/loaders/py.loader.toml";
    write_text(input, "input");
    write_text(f.ws + "/before.py", "def load(path, out):\n    out.tensor('w', [1.0])\n");
    write_text(f.ws + "/update.py", R"PY(import fcntl

def load(path, out):
    with open(str(path) + ".hold", "rb") as hold:
        with open(str(path) + ".ready", "w") as ready:
            ready.write("load\n")
        fcntl.flock(hold, fcntl.LOCK_SH)
    out.tensor("w", [2.0])
)PY");
    const auto recipe = [&](const std::string& script, const std::string& output) {
        return "caliper_loader = 0\n[loader]\nid = \"py\"\n[input]\npath = \"data/in.bin\"\nreader = \"python\"\n"
               "[reader]\nscript = \"" + script + "\"\npython = " + json(python).dump() +
               "\n[[output]]\nname = \"" + output + "\"\ntensor = \"w\"\n";
    };
    ok(*f.s, "loader.create", {{"text", recipe("before.py", "previous")}, {"run", true}});

    SessionOptions options;
    options.job_worker = [&](auto run) { task = std::move(run); };
    f.reopen(std::move(options));
    auto reader = f.s->store().read_handle();
    const auto before = reader.get("py");
    REQUIRE_FALSE(before.error);
    REQUIRE(read_text(recipe_file) == before.record.recipe);
    const auto catalog = ok(*f.s, "catalog.list");
    REQUIRE(catalog.at("entries").size() == 1);
    REQUIRE(catalog.at("entries").at(0).at("id") == "tensor:previous");
    const auto sample = reader.sample("tensor:previous");
    REQUIRE_FALSE(sample.error);
    REQUIRE(sample.value.at("slice").at("values") == json{1.0});

    // The writer stays open until the worker ends, even when Python fails to start.
    const auto ready_path = input + ".ready";
    REQUIRE(::mkfifo(ready_path.c_str(), S_IRUSR | S_IWUSR) == 0);
    const UpdateFd ready{::open(ready_path.c_str(), O_RDWR | O_CLOEXEC)};
    REQUIRE(ready.fd >= 0);
    // The lock releases before the worker joins, also on an exception.
    std::future<ssize_t> worker;
    UpdateFd hold{::open((input + ".hold").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR)};
    REQUIRE(hold.fd >= 0);
    REQUIRE(::flock(hold.fd, LOCK_EX) == 0);

    const auto text = recipe("update.py", "current");
    CommandInvocation call;
    call.name = "loader.update";
    call.origin = kUi;
    call.args = {{"id", "py"}, {"text", text}, {"run", true}};
    auto receipt = f.s->invoke(std::move(call));
    REQUIRE_MESSAGE(receipt.ok, receipt.error.message);
    REQUIRE(receipt.result().contains("job"));
    REQUIRE(task);
    worker = std::async(std::launch::async, [&] {
        task();
        // Wake the reader even if Python could not enter load().
        return ::write(ready.fd, "\n", 1);
    });

    const bool in_load = caliper_test::read_line(ready.fd) == "load";
    if (in_load && cancel) {
        // The update passes its commit point before it calls load().
        const auto reply = invoke(*f.s, "job.cancel", receipt.result());
        CHECK(reply.ok);
        CHECK(reply.result() == json{{"requested", false}});
    } else if (in_load) {
        const auto visible = reader.get("py");
        CHECK_FALSE(visible.error);
        caliper_test::check_loader_row(visible.record, before.record);
        CHECK(read_text(recipe_file) == before.record.recipe);
        const auto listed = invoke(*f.s, "catalog.list");
        CHECK(listed.ok);
        CHECK(listed.result() == catalog);
        CHECK(reader.sources().size() == 1);
        const auto output = reader.sample("tensor:previous");
        CHECK_FALSE(output.error);
        CHECK(output.value == sample.value);
    }
    hold.close();
    CHECK(worker.get() == 1);

    const auto result = f.s->follow_job(std::move(receipt));
    INFO(result.error.code << ": " << result.error.message);
    REQUIRE(in_load);
    REQUIRE(result.ok);
    CHECK(result.result().at("outputs") == json{"tensor:current"});
    const auto saved = reader.get("py");
    REQUIRE_FALSE(saved.error);
    CHECK(saved.record.recipe == write_loader(parse_loader(text).loader));
    CHECK(read_text(recipe_file) == saved.record.recipe);
    const auto entries = ok(*f.s, "catalog.list").at("entries");
    REQUIRE(entries.size() == 1);
    CHECK(entries.at(0).at("id") == "tensor:current");
    const auto output = reader.sample("tensor:current");
    REQUIRE_FALSE(output.error);
    CHECK(output.value.at("slice").at("values") == json{2.0});
}

}  // namespace

TEST_CASE("a Python loader update keeps the previous recipe and outputs visible during load") {
    check_held_python_update("python-update-visibility", false);
}

TEST_CASE("a Python loader update reports its result after refusing cancellation during load") {
    check_held_python_update("python-update-cancel", true);
}

TEST_CASE("a failed recipe rollback reports the blocked file and the Python run error") {
    const std::string python = CALIPER_BUILDER_TEST_PYTHON;
    if (python.empty()) {
        MESSAGE("Skipped: CALIPER_BUILDER_TEST_PYTHON is not set, so this case does not run Python.");
        return;
    }
    Fixture f("loader-rollback");
    const std::string file = f.ws + "/loaders/scores.loader.toml";
    const std::string recipe =
        "caliper_loader = 0\n[loader]\nid = \"scores\"\n[input]\npath = \"data/metrics.csv\"\n"
        "reader = \"python\"\n[reader]\nscript = \"scripts/fail.py\"\npython = \"" + python +
        "\"\n[[output]]\nname = \"scores\"\ntensor = \"w\"\n";
    // Replace only the candidate recipe with a nonempty folder. Neither a
    // rename over the folder nor a removal of the folder can succeed.
    write_text(f.ws + "/scripts/fail.py", R"PY(from pathlib import Path

def load(path, out):
    folder = Path(path).parent.parent / "loaders"
    candidate = next(p for p in folder.iterdir() if "fail.py" in p.read_text())
    candidate.unlink()
    candidate.mkdir()
    (candidate / "keep").write_text("original")
    raise ValueError("broken input")
)PY");
    CommandResult failed;
    SUBCASE("create") {
        failed = invoke(*f.s, "loader.create", {{"text", recipe}, {"run", true}});
        CHECK(f.s->store().list().empty());
        CHECK_FALSE(fs::exists(file));
        CHECK(ok(*f.s, "loader.list").at("loaders").empty());
    }
    SUBCASE("update") {
        const std::string previous =
            "caliper_loader = 0\n[loader]\nid = \"scores\"\n[input]\npath = \"data/metrics.csv\"\n"
            "[[output]]\nname = \"scores\"\n";
        write_text(file, previous);
        f.reopen();
        REQUIRE(f.s->store().get("scores").error.ok());
        failed = invoke(*f.s, "loader.update", {{"id", "scores"}, {"text", recipe}, {"run", true}});
        CHECK(f.s->store().get("scores").record.recipe == previous);
        CHECK(ok(*f.s, "loader.describe", {{"id", "scores"}}).at("text") == previous);
        CHECK(fs::is_regular_file(file));
        if (fs::is_regular_file(file)) CHECK(read_text(file) == previous);
    }
    CHECK_FALSE(failed.ok);
    CHECK(failed.error.code == caliper_codes::kLoaderIo);
    CHECK(failed.error.where == file);
    CHECK(failed.error.message.find(caliper_codes::kLoaderPythonFailed) != std::string::npos);
    CHECK(failed.error.message.find("broken input") != std::string::npos);
    CHECK(read_text(file + ".tmp/keep") == "original");
}
