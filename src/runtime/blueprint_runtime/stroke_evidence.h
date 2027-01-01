// Matches stroke input to model evaluations and synchronized panel frames.
#pragma once

#include "runtime/interface_engine/ui_live.h"
#include "core/session/evaluation_frame.h"

#include <core/commands/command.h>
#include <core/session/history.h>
#include <core/session/intervene_commands.h>
#include <core/session/page_ink.h>
#include <core/session/resolve.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host { class BlueprintRuntime; }

namespace caliper_host::stroke {

struct UnsupportedPin {
    std::string panel;
    std::string pin;
};

struct Bindings {
    using Lane = caliper_builder::AcceptedEvaluations::Lane;
    Lane full, scores;
    bool combined = false;
    bool pages = false;  // the pad paints the pen input of the browser pages too
    std::string owner;   // the evaluation owner of the blueprint: one workspace and one instrument
    std::string pad, evidence;
    std::map<std::string, std::string> programs;

    static std::optional<Bindings> from(const caliper_builder::blueprint::Blueprint& bp,
                                        UnsupportedPin* unsupported = nullptr);
};

struct Full {
    std::string id;
    std::int64_t step;
    caliper_builder::TensorData frame;
    std::map<std::string, caliper_builder::TensorData> slots;
};
using Parent = std::shared_ptr<const Full>;

struct Pair {
    Parent full;
    caliper_builder::EvaluationTensor scores;
    caliper_builder::TensorData frame;
    int square;
    bool combined() const { return full->id == scores.id; }
    std::int64_t position() const;
};
using Selection = std::shared_ptr<const Pair>;

Parent read_full(const caliper_builder::TensorData& frame, bool allow_unstamped = false);
Selection match(Parent full, const caliper_builder::TensorData& frame);

// Before the first local request, discover saved pairs from the raw rings.
// The first submission transfers that baseline to the run.
class History {
public:
    using Submit = std::function<void(caliper_builder::EvaluationChange)>;
    History(const Bindings& group, caliper_builder::StepHistorySource& source)
        : source_(&source), baseline_{group.full, group.scores, {}}, combined_(group.combined) {}
    History(const Bindings& group, Submit submit)
        : submit_(std::move(submit)), baseline_{group.full, group.scores, {}}, combined_(group.combined) {}
    void bind(std::shared_ptr<const caliper_builder::EvaluationFrame> frame,
              std::optional<caliper_builder::CursorState> asked = {}) {
        frame_ = std::move(frame);
        asked_ = std::move(asked);
    }
    void refresh(const Bindings& bindings, caliper_builder::DataSources* sources = nullptr);
    bool claim(const std::string& run, const Selection& current = {});
    void accept(Selection pair);
    void publish(const std::string& run, const Pair& pair, bool stamped = true);
    Selection at(std::int64_t cursor, const Selection& current = {}) const;

private:
    friend class Controller;
    // A local replay owns its history. A session page receives only a
    // published input and a sink for accepted pairs.
    caliper_builder::StepHistorySource* source_ = nullptr;
    std::shared_ptr<const caliper_builder::EvaluationFrame> frame_;
    std::optional<caliper_builder::CursorState> asked_;
    Submit submit_;
    std::string run() const;
    caliper_builder::CursorState cursor() const;
    std::optional<caliper_builder::RetainedEvaluation> read(const std::string& id, std::int64_t step,
                                                            caliper_builder::DataSources* sources) const;
    using Ring = std::map<std::int64_t, caliper_builder::TensorData>;
    Ring parents_, children_;
    caliper_builder::AcceptedEvaluations baseline_;
    bool combined_;
    using Live = caliper_builder::AcceptedEvaluations::Live;
    Live live_;
    Live snapshot(const Pair* pair) const;
};

// A receipt stays with the exact submitted command through the existing
// pending control polls. Only the display thread reads and writes it.
using Receipt = std::shared_ptr<std::optional<bool>>;

// Return true when the page must submit the poll on this pass.
bool advance_evaluation(caliper_builder::CommandInvocation& poll, const Receipt& receipt,
                        const caliper_builder::CommandResult& result);

// A revoked flight still owns its control, but cannot change a panel notice.
enum class CommandState { retired, drain, current };

struct Request {
    caliper_ui::UiCommandCall command;
    Receipt receipt;
};

// An open stroke on the pad, from its first point to its release or cancel.
struct Stroke {
    std::string window;   // the browser page that draws it, empty for the app window
    std::uint64_t gesture = 0;
    double x = 0, y = 0;  // the last point, in cells
};

// The drawing of one instrument. A controller ends at each attachment, each new run and each change of
// the open blueprint, thus the runtime keeps the drawing and gives it to the next controller.
struct Ink {
    std::vector<float> pixels;
    int square = 6;
    std::string result;   // the accepted evaluation of these pixels at this square, or empty
    bool earlier = false; // the drawing waits for its result and shows the one of an earlier edit
    std::uint64_t serial = 0;   // the last input of a browser page that the pixels have
};

class Controller {
public:
    Controller(Bindings group, caliper_builder::StepHistorySource& source, std::optional<Ink> ink = {});
    Controller(Bindings group, History::Submit submit, std::optional<Ink> ink = {});
    // `asked`: the cursor that the window asked for and that the frame does not include.
    void bind(std::shared_ptr<const caliper_builder::EvaluationFrame> frame,
              std::optional<caliper_builder::CursorState> asked = {}) {
        history_.bind(std::move(frame), std::move(asked));
    }
    // The pen input of the browser pages, in its order. The pad paints what the ink does not have yet.
    void take_input(std::shared_ptr<const caliper_builder::StrokeInputs> input) { input_ = std::move(input); }
    // The ink for the browser pages. The caller names the instrument.
    caliper_builder::PageInk page_ink() const;
    ~Controller();
    const Bindings bindings;
    // `run_step` is the step that the attached run states, and none before its first step.
    bool begin(caliper_builder::DataSources* sources,
               int square, bool writable, bool pad_stopped, bool evidence_stopped, float dt,
               std::optional<std::int64_t> run_step = {});
    // The drawing to keep, and none before the first edit.
    std::optional<Ink> ink() const;
    void prepare(caliper_ui::UiFrameInput& input, bool previous,
                 const caliper_builder::ValueStore* store = nullptr) const;
    // Removes the inputs of the group from `out`. True when it took one of them.
    // `target` is the target class of the window in this draw, for a page that has no value store.
    bool intake(const caliper_ui::UiFrameInput& input, caliper_ui::UiPanelDrawOutput& out, int stamp,
                const caliper_builder::ValueStore* store = nullptr, std::optional<int> target = {});
    void accept_input(bool followed);
    void fail(const std::string& panel);
    std::optional<Request> submit(const std::string& panel);
    void admitted(std::shared_ptr<caliper_builder::EvaluationWatch> watch);
    void deferred(const std::optional<caliper_builder::EvaluationRoute>& blocked);
    caliper_builder::Error notice() const;
    const std::string& problem() const { return problem_; }
    std::uint64_t revision() const { return revision_; }
    // The open gesture of the app window, or 0.
    std::uint64_t gesture() const;
    std::uint64_t submitted() const { return submitted_; }
    const std::vector<float>& pixels() const { return pixels_; }
    std::optional<std::uint64_t> waiting_revision() const;
    const caliper_ui::UiCommandCall* active_command() const;
    std::uint64_t active_revision() const { return full_ ? full_->revision : 0; }
    std::string displayed_id() const { return shown_ ? shown_->full->id : std::string{}; }
    static CommandState command_state(const BlueprintRuntime& runtime, const caliper_builder::CommandInvocation& poll,
                                      const Receipt& receipt, std::uint64_t generation);
    std::vector<caliper_ui::UiStateWrite> writes;
    std::vector<caliper_ui::UiCursorWrite> follow;
    bool invalidated = false;
    std::uint64_t current = 1, wanted = 1;
    using Placements = std::map<std::string, caliper_ui::UiLivePanel::Placement>;
    bool ready(const Placements& places) const;
    void stage(Placements& places, caliper_builder::DataSources* sources = nullptr);
    // The cursor did not change since begin(), or since the edit that it took.
    bool same_cursor() const;
    bool live() const { return cursor_.live; }
    // The shown result does not belong to the current drawing yet. A new evaluation of the same
    // drawing at a newer step is no such wait: the shown result stays correct for its step.
    bool updating() const;
    bool preparing() const { return current != wanted && !(received_ && ink_answered()); }
    std::string work_id() const {
        if (bindings.combined) return displayed_id();
        return work_ ? work_->id : std::string{};
    }

private:
    struct Flight {
        Request request;
        Parent parent;
        std::int64_t latest = 0;
        caliper_builder::TensorData frame;
        double age = 0;
        bool revoked = false;
        std::uint64_t revision = 0;
        std::shared_ptr<caliper_builder::EvaluationWatch> watch{};
    };
    struct Completion {
        Selection pair;
        std::string run;
        std::int64_t latest;
        bool stamped = true;
    };
    struct Edit {
        std::vector<float> pixels;
        std::string action;
        bool reset_stamp;
        std::optional<caliper_ui::UiCommandCall> intent;
        std::vector<Stroke> strokes{};
        std::vector<std::vector<float>> rasters{};
        std::uint64_t serial = 0;
        bool late = false;   // only input for closed gestures, while the cursor is held
    };
    // Reads the edit of a pad that paints the input of the pages too, and that of an earlier pad with one gesture.
    std::optional<Edit> read_edit(const caliper_ui::UiCommandCall& command) const;
    std::optional<Edit> read_gesture_edit(const caliper_ui::UiCommandCall& command) const;
    void close_strokes();
    void poll(std::optional<Flight>& flight, caliper_builder::DataSources* sources, float dt);
    void poll_live(caliper_builder::DataSources* sources);
    void retire_full();
    void accept_scores();
    void revoke_scores();
    bool needs_scores() const;
    void restore(caliper_builder::DataSources* sources);
    void adopt(std::optional<Ink> ink);
    bool routed(const caliper_builder::DataSources* sources) const;
    caliper_builder::EvaluationRoute route(caliper_builder::DataSources* sources) const;
    bool ink_answered() const;
    bool step_due() const;
    std::int64_t newest_step() const;
    void change_square(int square);
    void replace();
    History history_;
    Parent work_;
    Selection live_, shown_, next_;
    std::optional<Completion> received_;
    std::optional<Flight> full_, scores_;
    std::optional<caliper_ui::UiCommandCall> waiting_, child_;
    std::optional<Edit> edit_;
    std::vector<float> pixels_ = std::vector<float>(784);
    // The open strokes, and for each group of them the ink as it is without that group, which a cancel needs: raster i
    // leaves out stroke k when bit k of i + 1 is set. With one raster for each stroke, two cancels would bring back a
    // part of the first stroke.
    std::vector<Stroke> strokes_;
    std::vector<std::vector<float>> rasters_;
    std::shared_ptr<const caliper_builder::StrokeInputs> input_;
    std::uint64_t input_serial_ = 0;   // the last input of a page that the ink has
    std::uint64_t submitted_ = 0, live_revision_ = 0;
    std::optional<caliper_builder::EvaluationRoute> blocked_;
    std::string problem_;
    caliper_builder::CursorState cursor_;
    std::uint64_t revision_ = 0, epoch_ = 1, serial_ = 1;
    int square_ = 6;
    std::optional<int> local_target_;
    std::int64_t scored_latest_ = -1;
    std::optional<std::int64_t> run_step_;
    std::optional<Ink> restored_;   // the drawing of the controller before, until the first draw reads its result
    bool connected_ = true;
    bool writable_ = false, missing_ = false, pad_stopped_ = false, evidence_stopped_ = false;
    bool need_full_ = false, has_ink_ = false, previous_ = false;
    double full_retry_ = 1, scores_retry_ = 1;
};

}  // namespace caliper_host::stroke
