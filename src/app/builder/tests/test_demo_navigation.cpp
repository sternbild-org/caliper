// The old session stays open while a host job prepares the demo files. A change of the document after the
// person's answer needs a new answer before the close.
#include "app/builder/demo_open.h"
#include "app/builder/save_prompt.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/jobs/job_system.h"
#include "core/session/events.h"
#include "core/session/session.h"
#include "core/workspace/workspace_files.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

namespace cb = caliper_builder;
namespace fs = std::filesystem;

namespace {

// The frame loop's steps from the launch to the close, over a real session, save prompt and host job.
struct DemoSwitch {
    fs::path root = blueprint_test::fresh_dir("demo-switch");
    std::optional<blueprint_test::PageSession> session;
    caliper_host::SavePrompt prompt;
    caliper_host::BuiltInDemo demo;
    std::shared_ptr<cb::EventRing> events = std::make_shared<cb::EventRing>();
    caliper_host::JobSystem jobs;
    caliper_host::DemoPreparation pending;
    std::optional<caliper_workspace::WorkspaceLock> lock;
    std::uint64_t job = 0;

    DemoSwitch() {
        jobs.set_events(events);
        blueprint_test::write_instrument(root / "ws", "meter", "Meter");
        session.emplace(root / "ws");
        session->open("meter");
        demo.id = "sample";
        demo.title = "Sample";
        demo.source_dir = (root / "bundle").string();
        fs::create_directories(root / "bundle");
        std::ofstream(root / "bundle/demo.toml") << "caliper_demo = 1\n";
        fs::create_directories(root / "demos/sample/workspace");
    }

    void edit(const std::string& description) {
        cb::CommandInvocation change;
        change.name = "blueprint.set_text";
        change.args = {{"text", "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter'\ndescription = '" +
                                    description + "'\n"}};
        REQUIRE(session->app.session()->invoke(std::move(change)).ok);
    }

    // The prompt reads the instrument list on a worker before it asks.
    void settle() {
        session->frames_until([&] {
            prompt.frame(session->app);
            return prompt.is_open() || !prompt.waiting();
        });
    }

    void answer(caliper_builder::SaveAnswer a) {
        REQUIRE(prompt.is_open());
        REQUIRE(prompt.answer(a));
        prompt.frame(session->app);
    }

    // The person launches the demo. The job then waits for the lock of the demo workspace.
    void launch() {
        bool answered = false;
        caliper_host::request_demo_workspace(prompt, session->app.workspace(), demo, [&] { answered = true; });
        settle();
        if (prompt.is_open()) answer(caliper_builder::SaveAnswer::dont_save);
        REQUIRE(answered);
        std::error_code error;
        lock.emplace(root / "demos/sample/workspace", error);
        REQUIRE_FALSE(error);
        const auto started = pending.start(jobs, demo, (root / "demos").string());
        REQUIRE_MESSAGE(started.refusal.empty(), started.refusal);
        job = started.id;
    }

    void end_job() {
        lock.reset();
        const cb::EventFilter filter{{cb::EventKind::job}, {}, job};
        for (;;) {
            auto view = events->snapshot(filter);
            REQUIRE_FALSE(view.events.empty());
            const std::string state = view.events.back().fields.at("state");
            if (state == "done" || state == "failed" || state == "cancelled") {
                REQUIRE(state == "done");
                return;
            }
            REQUIRE(events->wait(view.cursor, filter));
        }
    }

    // As CaliperApp::finish_demo_preparation() asks, then the prompt's frames.
    bool waits_for_answer() {
        const auto* done = pending.finished(jobs);
        REQUIRE(done);
        const bool waits = caliper_host::demo_needs_answer(prompt, session->app, session->app.workspace(), *done,
                                                           [this] { pending.refuse(); });
        settle();
        return waits;
    }

    bool taken_as_cancelled() {
        const auto result = pending.take(jobs);
        REQUIRE(result.has_value());
        return result->cancelled;
    }
};

}  // namespace

TEST_CASE("demo switch: a change during the preparation asks the save question, and Cancel drops the result") {
    DemoSwitch test;
    test.launch();   // the document has no unsaved change at this answer
    test.edit("During the job");
    test.end_job();
    CHECK(test.waits_for_answer());
    CHECK(test.prompt.name() == "Meter");
    test.answer(caliper_builder::SaveAnswer::cancel);
    CHECK_FALSE(test.prompt.waiting());
    CHECK_FALSE(test.waits_for_answer());
    CHECK(test.taken_as_cancelled());
}

TEST_CASE("demo switch: only a change after Don't Save asks the save question again") {
    DemoSwitch test;
    test.edit("Before the launch");
    test.launch();
    SUBCASE("No change") {
        test.end_job();
    }
    SUBCASE("A change") {
        test.edit("During the job");
        test.end_job();
        CHECK(test.waits_for_answer());
        test.answer(caliper_builder::SaveAnswer::dont_save);
    }
    CHECK_FALSE(test.waits_for_answer());
    CHECK_FALSE(test.prompt.waiting());
    CHECK_FALSE(test.taken_as_cancelled());
}
