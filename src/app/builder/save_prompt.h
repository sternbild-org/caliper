// SavePrompt holds a person's action until the app can replace or close the open blueprint.
// The frame thread owns the question, its answer and the action. Save Prompt View draws the
// modal. The command layer handles approvals for actions that an agent requests.
// Save resumes the action after a successful save. A failed save keeps the question open
// with the error. Don't Save resumes the action at once. Cancel drops the action.
//
// The app can call ask() and answer() inside or outside the ImGui frame. Only frame()
// runs the action, between frames. The browser sends the question ID with app.decide_save.
// The hidden app reports the question on stderr. Its input driver answers with the save
// step. SIGTERM and the driver's quit step close the hidden app without a question.
#pragma once

#include "app/builder/app_session.h"
#include "app/builder/instrument_actions.h"

#include <core/commands/command.h>
#include <core/session/page_tab.h>

#include <cstdint>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <utility>

namespace caliper_host {

class SavePrompt {
public:
    InstrumentActions instruments;

    using Log = std::function<void(const std::string& event, const std::string& object, const std::string& detail)>;
    void set_log(Log log);

    // While the workspace opens, the app cannot read the blueprint yet.
    // An unknown state must not allow a close without a save check.
    enum class Unsaved { no, yes, unknown };
    static Unsaved state(AppSession& app, std::string* id = nullptr, std::string* name = nullptr,
                         std::uint64_t* document_id = nullptr);

    // One of the person's actions that would replace or close the open blueprint:
    // `go` runs at the next frame() when the open blueprint has no unsaved
    // changes, or after Save or Don't Save. Cancel drops the action, also
    // while the workspace opens. When the open blueprint
    // turns out to have unsaved changes and its instrument id is `keep_id`,
    // `keep` runs instead of the question (opening the open blueprint's own
    // dashboard shows it, changes and all). False, and `go` dropped, while
    // another question is open. `dropped` runs when Cancel drops the action.
    bool ask(std::string what, std::function<void()> go, std::string keep_id = {},
             std::function<void()> keep = nullptr, bool resume_workspace = false,
             std::function<void()> dropped = nullptr);

    // The open blueprint has no unsaved change, or Don't Save of the last action answered for each one.
    bool answered_for(AppSession& app) const;

    // Hold the close until the workspace opens and the save check completes.
    bool hold_close(AppSession& app, std::function<void()> quit);

#if CALIPER_WITH_BUILDER
    // ⌘S of the builder (InstrumentActions::offer_save). While the question or
    // its Save dialog is open it does nothing and returns true, so the
    // question keeps its own Save and ends (a macOS app's Save does nothing
    // while a sheet shows).
    bool offer_save(AppSession& app, const std::string& id, std::function<void()> save);
#endif

    bool is_open() const;
    bool waiting_for_worker() const;
    bool waiting() const;
    const std::string& name() const;
    // The continuation can use this identity for work it queues.
    std::uint64_t document_id() const;

    // The answer, as a press on its button. False when no question is open, a save runs, or the question has an answer.
    // Before the question can ask, only Cancel is an answer.
    bool answer(caliper_builder::SaveAnswer a);
    // The answer to the question with this identity. False for a question that ended.
    bool answer(const std::string& question, caliper_builder::SaveAnswer a);
    // The words of the hidden input driver: "save", "dont-save" or "cancel".
    bool answer(const std::string& word);

    // Between two frames: decides a waiting check, acts on the answer, reads
    // the save's result, and runs `go`.
    void frame(AppSession& app);

    // The question as each window of the person shows it, the browser page too (PageProject::save). Empty while nothing
    // asks.
    std::optional<caliper_builder::SaveQuestion> question() const;

    // Inside the ImGui frame, after the page: the modal question while open. The dialog of the instrument actions asks
    // for a name in this window, thus the question itself does not draw then.
    void draw();

private:
    enum class State { idle, checking, opening, asking, saving, copying, copied };
    using Answer = caliper_builder::SaveAnswer;

    // The identity and the text of a document with unsaved changes.
    using Changes = std::optional<std::pair<std::uint64_t, std::string>>;
    static Changes changes(AppSession& app);

    void wait_for_workspace();
    bool same_document(AppSession& app) const;
    void cancel();
    void finish(Changes left = {});
    bool submit_save(AppSession& app);
    void say(const char* event, const std::string& line);

    State state_ = State::idle;
    std::optional<Answer> pending_;
    std::uint64_t serial_ = 0;   // of the last question
    std::uint64_t document_id_ = 0;
    std::string what_, name_, error_, keep_id_, original_id_;
    bool untitled_ = false;   // the open blueprint was never saved: Save asks for its name
    std::function<void()> go_, keep_, dropped_;
    bool resume_workspace_ = false;
    Changes left_;   // what Don't Save left behind
    Log log_;
    std::optional<std::future<caliper_builder::CommandResult>> request_;
};

}  // namespace caliper_host
