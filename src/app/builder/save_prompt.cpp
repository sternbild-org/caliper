// The frame thread checks the document again before it resumes an action after a save.
#include "app/builder/save_prompt.h"

#include "app/builder/save_prompt_view.h"
#include "app/shell/stderr_line.h"

#if CALIPER_WITH_BUILDER
#include <core/session/session.h>
#endif

#include <chrono>
#include <utility>

namespace caliper_host {

void SavePrompt::set_log(Log log) { log_ = std::move(log); }

SavePrompt::Unsaved SavePrompt::state(AppSession& app, std::string* id, std::string* name, std::uint64_t* document_id) {
    if (document_id) *document_id = 0;
#if CALIPER_WITH_BUILDER
    caliper_builder::Session* s = app.session();
    if (!s) return app.opening() ? Unsaved::unknown : Unsaved::no;
    const std::optional<caliper_builder::OpenBlueprint> open = s->open_blueprint();
    if (!open) return Unsaved::no;
    if (id) *id = open->id.value_or("");
    if (name) *name = open->blueprint.instrument.title.value_or(open->id.value_or("Untitled"));
    if (document_id) *document_id = open->document_id;
    return open->dirty ? Unsaved::yes : Unsaved::no;
#else
    (void)app, (void)id, (void)name;
    return Unsaved::no;
#endif
}

SavePrompt::Changes SavePrompt::changes(AppSession& app) {
#if CALIPER_WITH_BUILDER
    if (caliper_builder::Session* s = app.session())
        if (const auto open = s->open_blueprint(); open && open->dirty) return std::pair{open->document_id, open->text};
#else
    (void)app;
#endif
    return {};
}

bool SavePrompt::answered_for(AppSession& app) const {
    const Unsaved u = state(app);
    return u == Unsaved::no || (u == Unsaved::yes && changes(app) == left_);
}

bool SavePrompt::ask(std::string what, std::function<void()> go, std::string keep_id,
                     std::function<void()> keep, bool resume_workspace, std::function<void()> dropped) {
    if (state_ != State::idle) return false;
    what_ = std::move(what);
    go_ = std::move(go);
    dropped_ = std::move(dropped);
    keep_id_ = std::move(keep_id);
    keep_ = std::move(keep);
    resume_workspace_ = resume_workspace;
    error_.clear();
    pending_.reset();
    original_id_.clear();
    ++serial_;
    state_ = State::checking;
    return true;
}

bool SavePrompt::hold_close(AppSession& app, std::function<void()> quit) {
#if CALIPER_WITH_BUILDER
    if (instruments.active()) return true;
#endif
    if (state_ != State::idle) return true;
    const Unsaved u = state(app);
    if (u == Unsaved::no) return false;
    ask("quit", std::move(quit));
    if (u == Unsaved::unknown) wait_for_workspace();
    return true;
}

#if CALIPER_WITH_BUILDER
bool SavePrompt::offer_save(AppSession& app, const std::string& id, std::function<void()> save) {
    if (state_ != State::idle) return true;
    return instruments.offer_save(app, id, std::move(save));
}
#endif

bool SavePrompt::is_open() const { return state_ == State::asking || state_ == State::saving; }

bool SavePrompt::waiting_for_worker() const { return state_ == State::opening; }

bool SavePrompt::waiting() const { return state_ != State::idle; }

const std::string& SavePrompt::name() const { return name_; }

std::uint64_t SavePrompt::document_id() const { return document_id_; }

bool SavePrompt::answer(caliper_builder::SaveAnswer a) {
    const bool waits = state_ == State::checking || waiting_for_worker();
    if (pending_ || !(state_ == State::asking || (waits && a == Answer::cancel))) return false;
    pending_ = a;
    return true;
}

bool SavePrompt::answer(const std::string& question, caliper_builder::SaveAnswer a) {
    return question == std::to_string(serial_) && answer(a);
}

bool SavePrompt::answer(const std::string& word) {
    return word == "save" ? answer(Answer::save) : word == "dont-save" ? answer(Answer::dont_save)
         : word == "cancel" && answer(Answer::cancel);
}

void SavePrompt::frame(AppSession& app) {
    if (state_ == State::copied) {
        if (same_document(app)) finish();
        else cancel();
        return;
    }
    if (state_ == State::checking || waiting_for_worker()) {
        if (pending_ == Answer::cancel) {
            pending_.reset();
            cancel();
            return;
        }
        std::string id;
        const Unsaved u = state(app, &id, &name_, &document_id_);
        if (u == Unsaved::unknown) return wait_for_workspace();
        state_ = State::checking;
        const bool same = !keep_id_.empty() && id == keep_id_;
        const bool resume = app.restored_document() && (same || resume_workspace_);
        if (keep_ && ((same && u == Unsaved::yes) || resume)) {
            state_ = State::idle;
            std::function<void()> keep = std::move(keep_);
            go_ = nullptr;
            keep_ = nullptr;
            dropped_ = nullptr;
            keep();
            return;
        }
        if (u == Unsaved::no) {
            finish();
            return;
        }
#if CALIPER_WITH_BUILDER
        const auto original = instruments.original(app, id);
        if (!original) return;
        original_id_ = *original ? id : "";
        untitled_ = id.empty();
#endif
        state_ = State::asking;
        say("save changes", "Save changes to " + name_ + "? waiting for Save, Don't Save or Cancel (" + what_ + ")");
    }
    if (state_ == State::asking && pending_) {
        const Answer a = *std::exchange(pending_, {});
        if (a == Answer::cancel || !same_document(app)) {
            cancel();
        } else if (a == Answer::dont_save) {
            say("don't save", "Don't Save: " + name_ + " is left unsaved");
            finish(changes(app));
#if CALIPER_WITH_BUILDER
        } else if (!original_id_.empty()) {
            instruments.save_original(app, original_id_,
                                      [this](bool saved) { state_ = saved ? State::copied : State::asking; });
            state_ = State::copying;
        } else if (untitled_) {
            // Never saved: the Save dialog asks for its name first (VS Code,
            // Xcode, JetBrains). Its Cancel cancels what waited, as Cancel
            // here does.
            instruments.save_untitled(app, [this](bool saved) {
                if (saved) {
                    state_ = State::copied;
                    return;
                }
                cancel();
            });
            state_ = State::copying;
#endif
        } else if (!submit_save(app)) {
            error_ = "the session is not open";
            say("save failed", "Save failed: " + error_);
        }
    }
#if CALIPER_WITH_BUILDER
    if (state_ == State::saving && request_ &&
        request_->wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const caliper_builder::CommandResult r = request_->get();
        request_.reset();
        if (r.ok) {
            if (same_document(app)) {
                say("saved", "Save: " + name_ + " saved");
                finish();
            } else cancel();
        } else {
            // The question stays, with the reason, so nothing is lost.
            error_ = r.error.message.empty() ? r.error.code : r.error.message;
            state_ = State::asking;
            say("save failed", "Save failed: " + error_);
        }
    }
#endif
}

std::optional<caliper_builder::SaveQuestion> SavePrompt::question() const {
    using Shown = caliper_builder::SaveQuestion::State;
    if (waiting_for_worker()) return caliper_builder::SaveQuestion{std::to_string(serial_), {}, Shown::waiting, false, {}};
    if (!is_open() && state_ != State::copying) return {};
    return caliper_builder::SaveQuestion{std::to_string(serial_), name_, state_ == State::asking ? Shown::asking
                                             : state_ == State::saving ? Shown::saving : Shown::naming,
                                         !original_id_.empty(), error_};
}

void SavePrompt::draw() {
    if (const auto a = draw_save_prompt(question())) answer(*a);
}

void SavePrompt::wait_for_workspace() {
    if (waiting_for_worker()) return;
    state_ = State::opening;
    say("wait", "Waiting for the workspace to open before " + what_);
}

bool SavePrompt::same_document(AppSession& app) const {
    std::uint64_t id = 0;
    return state(app, nullptr, nullptr, &id) != Unsaved::unknown && id == document_id_;
}

void SavePrompt::cancel() {
    say("cancel", "Cancel: " + what_ + " is not done");
    state_ = State::idle;
    go_ = nullptr;
    keep_ = nullptr;
    std::function<void()> dropped = std::move(dropped_);
    dropped_ = nullptr;
    if (dropped) dropped();
}

void SavePrompt::finish(Changes left) {
    state_ = State::idle;
    left_ = std::move(left);
    std::function<void()> go = std::move(go_);
    go_ = nullptr;
    keep_ = nullptr;
    dropped_ = nullptr;
    if (go) go();
}

bool SavePrompt::submit_save(AppSession& app) {
#if CALIPER_WITH_BUILDER
    caliper_builder::Session* s = app.session();
    if (!s) return false;
    caliper_builder::CommandInvocation inv;
    inv.name = "instrument.save";
    // A named draft and a bundled instrument each use their own dialog.
    inv.args = {{"document_id", document_id_}, {"overwrite", true}};
    inv.origin = caliper_builder::CommandOrigin::ui;
    request_ = s->queue().submit_following(std::move(inv));
    state_ = State::saving;
    return true;
#else
    (void)app;
    return false;
#endif
}

void SavePrompt::say(const char* event, const std::string& line) {
    caliper_host::StderrLine() << "[save] " << line;
    if (log_) log_(event, name_, what_);
}

}  // namespace caliper_host
