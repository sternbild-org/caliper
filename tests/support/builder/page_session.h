// Each test opens one workspace on the frame thread. The fixture checks the
// open result and drains the queue. Command jobs still use the real worker.
#pragma once

#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "core/commands/command.h"
#include "core/session/events.h"
#include "support/headless_page_ui.h"

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <sstream>
#include <string>

namespace blueprint_test {

struct HeadlessPageUi : caliper_test::HeadlessPageUi {
    using caliper_test::HeadlessPageUi::frame;
    void frame(caliper_host::AppSession& app, const std::function<void()>& draw);
};

struct PageSession {
    explicit PageSession(const std::filesystem::path& ws,
                         std::shared_ptr<caliper_builder::EventRing> events = {},
                         caliper_host::AppSession::Hooks hooks = {});
    ~PageSession();

    void finish_jobs();
    void frames_until(const std::function<bool()>& done);
    caliper_builder::CommandResult answer(std::future<caliper_builder::CommandResult>& result);
    void finish_list();
    void scan(const std::function<void()>& sequence);
    void open(const std::string& id);

    std::ostringstream err;
    caliper_host::AppSession app;
    caliper_host::BlueprintPage page;
};

void write_instrument(const std::filesystem::path& ws, const std::string& id, const std::string& title);
void write_live_panel(const std::filesystem::path& ws, const std::string& id);
void write_text_panel(const std::filesystem::path& ws, const std::string& id);

}  // namespace blueprint_test
