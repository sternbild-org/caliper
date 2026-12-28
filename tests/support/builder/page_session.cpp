// The session fixture publishes the frame before the page draws and drains jobs through the command queue.
#include "page_session.h"

#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/events.h"
#include "core/session/session.h"
#include "core/workspace/workspace_files.h"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <ios>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace blueprint_test {

using caliper_host::AppSession;

void HeadlessPageUi::frame(AppSession& app, const std::function<void()>& draw) {
    if (auto* session = app.session()) session->publish_frame();
    frame(draw);
}

PageSession::PageSession(const std::filesystem::path& ws,
                         std::shared_ptr<caliper_builder::EventRing> events, AppSession::Hooks hooks) {
    AppSession::Options opts;
    opts.workspace = std::filesystem::canonical(ws).string();
    opts.chosen = true;
    opts.from = "--workspace";
    opts.events = std::move(events);
    hooks.err = &err;
    hooks.run_job = [](const std::string&, std::function<void()> work) {
        work();
        return std::string();
    };
    app.start(opts, hooks);
    app.ensure_open();
    app.frame();
    REQUIRE_MESSAGE(app.session(), app.open_error());
}

PageSession::~PageSession() {
    app.close();
    page.shutdown();
}

void PageSession::finish_jobs() {
    auto& queue = app.session()->queue();
    while (app.has_command_jobs()) {
        queue.wait_for_work();
        app.frame();
    }
}

// Runs frames until `done`. A frame ends its queue work at its time budget, thus a slow
// command can move the answer of the next command to a later frame.
void PageSession::frames_until(const std::function<bool()>& done) {
    app.frame();
    while (!done()) {
        app.session()->queue().wait_for_work();
        app.frame();
    }
}

caliper_builder::CommandResult PageSession::answer(std::future<caliper_builder::CommandResult>& result) {
    frames_until([&] { return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    return result.get();
}

void PageSession::finish_list() {
    app.session()->queue().drain();
    finish_jobs();
}

void PageSession::scan(const std::function<void()>& sequence) {
    auto& session = *app.session();
    finish_jobs();
    {
        std::error_code ec;
        caliper_workspace::WorkspaceLock hold(session.workspace(), ec);
        REQUIRE_FALSE(ec);
        caliper_builder::CommandInvocation list;
        list.name = "instrument.list";
        auto result = session.queue().submit(std::move(list));
        session.queue().drain();
        REQUIRE(result.get().ok);
        sequence();
    }
    finish_jobs();
}

void PageSession::open(const std::string& id) {
    REQUIRE(page.request_open(app, id));
    std::string error;
    frames_until([&] { return page.request_answered(&error); });
    REQUIRE_MESSAGE(error.empty(), error);
    REQUIRE(page.take_open(app));
    page.enter(app);
}

void write_instrument(const std::filesystem::path& ws, const std::string& id, const std::string& title) {
    const auto folder = ws / "instruments" / id;
    std::filesystem::create_directories(folder);
    std::ofstream(folder / (id + ".caliper.toml"))
        << "[instrument]\nid = 'test." << id << "'\nname = '" << title
        << "'\nversion = '1.0.0'\nkind = 'blueprint'\nblueprint = '" << id << ".blueprint.toml'\n";
    std::ofstream(folder / (id + ".blueprint.toml"))
        << "caliper_blueprint = 4\n[instrument]\ntitle = '" << title << "'\n";
}

void write_live_panel(const std::filesystem::path& ws, const std::string& id) {
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
        << "[[panel]]\nid = '" << id << "'\nprimitive = 'series'\nbind = { y = 'loss' }\n"
           "[[source]]\nid = 'loss'\ncatalog = 'live:loss'\n";
}

void write_text_panel(const std::filesystem::path& ws, const std::string& id) {
    write_instrument(ws, "board", "Board");
    std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
        << "[[panel]]\nid = '" << id << "'\nprimitive = 'text'\noptions = { text = 'Note' }\n";
}

}  // namespace blueprint_test
