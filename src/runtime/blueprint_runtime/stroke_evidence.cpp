#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/base/load_log.h"

#include <core/session/values.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>

namespace caliper_host::stroke {
namespace cb = caliper_builder;
using namespace caliper_ui;
using nlohmann::json;
namespace {

struct Role {
    const char* name;
    std::vector<std::int64_t> shape;
};

// Shapes after the MNIST producer removes the single image's batch dimension.
const std::map<std::string, Role> roles{
    {"eval_input", {"single.input", {28, 28}}},
    {"eval_result", {"single.classification", {1, 795}}},
    {"eval_probs", {"single.probs", {1, 10}}},
    {"eval_conv1", {"single.conv1.act", {32, 26, 26}}},
    {"eval_conv2", {"single.conv2.act", {64, 24, 24}}},
    {"eval_pool1", {"single.dropout1.act", {64, 12, 12}}},
    {"eval_fc1_pre", {"single.fc1.act", {1, 128}}},
    {"eval_fc1", {"single.dropout2.act", {1, 128}}},
    {"eval_fc2", {"single.fc2.act", {1, 10}}},
};

bool finite(const cb::TensorData& t) {
    for (std::uint64_t i = 0; i < t.numel(); ++i)
        if (!std::isfinite(t.element(i))) return false;
    return true;
}

}  // namespace

cb::Error Controller::notice() const {
    if (problem_.empty()) return {};
    return {caliper_codes::kProgramResourcesUnavailable, problem_, bindings.pad};
}

std::optional<Bindings> Bindings::from(const cb::blueprint::Blueprint& bp, UnsupportedPin* unsupported) {
    if (unsupported) *unsupported = {};
    if (bp.evaluation_owner.empty()) return {};
    using Versions = std::vector<std::uint32_t>;
    struct Piece {
        // The versions with these bindings. A saved workspace keeps its pins and its own copies of the pieces.
        Versions versions;
        std::vector<std::string> slots;
        bool found = false;
    };
    const bool combined = std::any_of(bp.programs.begin(), bp.programs.end(), [](const auto& program) {
        return program.piece && program.piece->name == "digit_draw_pad" && program.piece->version > 5;
    });
    std::map<std::string, Piece> pieces{
        {"digit_draw_pad", {combined ? Versions{6, 7, 8, 9, 10} : Versions{5}, {"eval_input", "eval_probs"}}},
        {"stroke_evidence", {combined ? Versions{3, 4, 5, 6} : Versions{2}, {"eval_reply"}}},
        {"conv_layer_maps", {combined ? Versions{4, 5} : Versions{3}, {"eval_conv1", "eval_conv2", "eval_probs"}}},
        {"pool_and_channel_detail", {combined ? Versions{4, 5, 6} : Versions{3},
                                     {"eval_conv1", "eval_conv2", "eval_pool1", "eval_probs"}}},
        {"dense_layer_response", {combined ? Versions{4, 5, 6} : Versions{3},
                                  {"eval_conv1", "eval_conv2", "eval_pool1", "eval_probs",
                                   "eval_fc1_pre", "eval_fc1", "eval_fc2"}}},
    };
    if (combined) pieces.at("stroke_evidence").slots.push_back("eval_reply_legacy");
    Bindings result;
    result.owner = bp.evaluation_owner;
    result.combined = combined;
    const cb::blueprint::Program* mismatch = nullptr;
    for (const auto& program : bp.programs) {
        if (!program.piece || !program.panel) continue;
        const auto& ref = *program.piece;
        auto piece = pieces.find(ref.name);
        if (piece == pieces.end()) continue;
        const auto* panel = bp.find_panel(*program.panel);
        if (piece->second.found || !panel || panel->primitive != cb::blueprint::Primitive::ui ||
            ref.from != cb::blueprint::PieceFrom::workspace ||
            !result.programs.emplace(panel->id, program.id).second) return {};
        // Other instruments can use individual pieces. Report a pin only for the complete group.
        const auto& versions = piece->second.versions;
        if (!mismatch && !std::count(versions.begin(), versions.end(), ref.version)) mismatch = &program;
        if (ref.name == "digit_draw_pad") {
            result.pad = panel->id;
            result.pages = ref.version > 8;
        }
        if (ref.name == "stroke_evidence") result.evidence = panel->id;
        piece->second.slots.push_back("eval_result");
        for (const auto& slot : piece->second.slots) {
            const auto binding = panel->bind.find(slot);
            if (binding == panel->bind.end() || binding->second.bindings.size() != 1) return {};
            const auto* source = bp.find_source(binding->second.bindings.front());
            if (!source || !source->transforms.empty() || source->evaluation_catalog.empty()) return {};
            const bool scores = slot == (result.combined ? "eval_reply_legacy" : "eval_reply");
            const auto role = scores ? "reply" : slot == "eval_reply" ? "single.occlusion" : roles.at(slot).name;
            if (source->evaluation_role != role || (scores && source->catalog != "live:eval.reply.evidence"))
                return {};
            auto& lane = scores ? result.scores : result.full;
            const auto depth = cb::history_depth(bp, *source);
            if (depth <= 0 || (!lane.catalog.empty() && lane.catalog != source->evaluation_catalog)) return {};
            lane.catalog = source->evaluation_catalog;
            const auto limit = static_cast<std::size_t>(depth);
            if (slot == "eval_reply" && result.combined) lane.occlusion_depth = limit;
            else lane.depth = lane.depth ? std::min(lane.depth, limit) : limit;
        }
        piece->second.found = true;
    }
    if (result.programs.size() != pieces.size()) return {};
    if (mismatch) {
        const auto& ref = *mismatch->piece;
        if (unsupported) *unsupported = {*mismatch->panel, ref.name + " v" + std::to_string(ref.version)};
        return {};
    }
    return result;
}

Parent read_full(const cb::TensorData& frame, bool allow_unstamped) {
    auto full = std::make_shared<Full>();
    for (const auto& [slot, role] : roles) {
        auto value = cb::read_evaluation_tensor(frame, role.name);
        if (!value.step || *value.step < (allow_unstamped ? -1 : 0) || !value.parent_id.empty() ||
            value.tensor.shape() != role.shape || !finite(value.tensor)) return {};
        full->id = value.id;
        full->step = *value.step;
        full->slots.emplace(slot, std::move(value.tensor));
    }
    const auto& row = full->slots.at("eval_result");
    const auto& input = full->slots.at("eval_input");
    const auto& probs = full->slots.at("eval_probs");
    if (row.element(0) != static_cast<float>(full->step) ||
        std::memcmp(row.data() + sizeof(float), input.data(), input.nbytes()) ||
        std::memcmp(row.data() + 785 * sizeof(float), probs.data(), probs.nbytes())) return {};
    for (int i = 0; i < 10; ++i)
        if (probs.element(i) < 0 || probs.element(i) > 1) return {};
    full->frame = frame;
    return full;
}

Selection match(Parent full, const cb::TensorData& frame) {
    if (!full) return {};
    // A combined result is one immutable publication. An equal ID on a
    // second packet cannot establish that the activations and table agree.
    const bool combined = full->frame.data() == frame.data();
    auto scores = cb::read_evaluation_tensor(frame, combined ? "single.occlusion" : "reply");
    const auto& table = scores.tensor;
    if (!scores.step || table.rank() != 2 || table.shape()[1] != 12) return {};
    if (combined) {
        if (scores.id != full->id || !scores.parent_id.empty() || *scores.step != full->step) return {};
    } else if (*scores.step < 0 || scores.parent_id != full->id || scores.id == full->id) return {};
    for (int square : {1, 3, 5, 6}) {
        const int rows = 1 + (29 - square) * (29 - square);
        if (table.shape()[0] != rows) continue;
        if (!finite(table) || table.element(0) < 1 || table.element(0) > 16777215 ||
            table.element(0) != std::floor(table.element(0))) return {};
        for (int i = 0; i < rows; ++i) {
            if (table.element(i * 12) != table.element(0) ||
                table.element(i * 12 + 1) != static_cast<float>(*scores.step)) return {};
            if (combined) {
                // Use the Finished Stock tolerances for probability rows and
                // the original prediction. Legacy scores can use later weights.
                double sum = 0;
                for (int j = 0; j < 10; ++j) {
                    const auto p = std::exp(table.element(i * 12 + 2 + j));
                    if (!i && std::abs(p - full->slots.at("eval_probs").element(j)) > 1e-6) return {};
                    sum += p;
                }
                if (std::abs(sum - 1) > 1e-5) return {};
            }
        }
        return std::make_shared<Pair>(Pair{std::move(full), std::move(scores), frame, square});
    }
    return {};
}

std::int64_t Pair::position() const {
    return std::max(full->step, *scores.step);
}

static cb::AcceptedEvaluations::Record record(const Pair& pair) {
    return {pair.full->step, *pair.scores.step, pair.full->id, pair.scores.id, pair.full->frame, pair.frame};
}

History::Live History::snapshot(const Pair* pair) const {
    if (!combined_) return {};
    auto current = std::make_shared<cb::AcceptedEvaluations::Selection>();
    current->full = baseline_.full.catalog;
    current->scores = baseline_.scores.catalog;
    if (pair) current->pair = record(*pair);
    return current;
}

std::string History::run() const { return frame_ ? frame_->page->run : source_->run(); }

// The person decides if the pen is live. The step is the one of the frame, because the frame has the pair to show.
cb::CursorState History::cursor() const {
    if (!frame_) return source_->cursor();
    auto cursor = frame_->page->cursor;
    if (cursor.live) cursor.step = cursor.latest;
    if (asked_) cursor.live = asked_->live;
    return cursor;
}

std::optional<cb::RetainedEvaluation> History::read(const std::string& id, std::int64_t step,
                                                    cb::DataSources* sources) const {
    if (!frame_) return sources ? sources->read_evaluation(*source_, id, step) : source_->evaluation_at(id, step);
    const auto& raw = frame_->lanes.at(id).history->raw;
    const auto end = raw.upper_bound(step);
    if (end == raw.begin()) return {};
    const auto item = std::prev(end);
    return cb::RetainedEvaluation{item->first, static_cast<std::size_t>(std::distance(item, raw.end())), item->second};
}

bool History::claim(const std::string& run, const Selection& current) {
    auto next = snapshot(current.get());
    if (frame_) {
        const auto& history = *frame_->lanes.at(baseline_.scores.catalog).history;
        if (run != frame_->page->run || !history.can_claim ||
            (history.accepted && history.accepted->full.catalog != baseline_.full.catalog)) return false;
        submit_({frame_->epoch, run, baseline_, next, {}});
    } else if (!baseline_.claim(*source_, run, next)) return false;
    live_ = std::move(next);
    parents_.clear();
    children_.clear();
    baseline_.records.clear();
    return true;
}

void History::publish(const std::string& run, const Pair& pair, bool stamped) {
    auto next = snapshot(&pair);
    if (frame_) submit_({frame_->epoch, run, baseline_, next, record(pair), stamped});
    else baseline_.accept(*source_, run, record(pair), next, stamped);
    live_ = std::move(next);
}

void History::accept(Selection pair) {
    if (!parents_.count(pair->full->step) || (!pair->combined() && !children_.count(*pair->scores.step))) return;
    baseline_.replace(record(*pair));
}

Selection History::at(std::int64_t cursor, const Selection& current) const {
    const auto& id = baseline_.scores.catalog;
    const cb::AcceptedEvaluations::Record* best = nullptr;
    std::optional<cb::AcceptedEvaluations::Selection> held;
    if (frame_) {
        const auto& list = frame_->lanes.at(id).history->accepted;
        if (list && list->full.catalog != baseline_.full.catalog) return {};
        best = list ? list->at(cursor) : baseline_.at(cursor);
    } else {
        held = cb::AcceptedEvaluations::select(*source_, id, cursor);
        if (held && (!held->pair || held->full != baseline_.full.catalog)) return {};
        best = held ? &*held->pair : baseline_.at(cursor);
    }
    if (!best) return {};
    if (current && current->full->frame.data() == best->full.data() &&
        current->frame.data() == best->scores.data()) return current;
    return match(read_full(best->full), best->scores);
}

void History::refresh(const Bindings& bindings, cb::DataSources* sources) {
    if (frame_ ? frame_->lanes.at(bindings.scores.catalog).history->accepted != nullptr
               : cb::AcceptedEvaluations::select(*source_, bindings.scores.catalog, -1).has_value()) return;
    auto read = [&](const Bindings::Lane& lane, Ring& ring) {
        Ring retained;
        auto cursor = std::numeric_limits<std::int64_t>::max();
        bool changed = false;
        while (retained.size() < lane.depth) {
            auto item = this->read(lane.catalog, cursor, sources);
            if (!item || item->rank > lane.depth || item->step < 0 || item->step > cursor) break;
            auto prior = ring.find(item->step);
            changed |= prior == ring.end() || prior->second.data() != item->frame.data();
            retained.emplace(item->step, std::move(item->frame));
            cursor = item->step - 1;
        }
        changed |= retained.size() != ring.size();
        ring.swap(retained);
        return changed;
    };
    const bool full_changed = read(bindings.full, parents_);
    const bool scores_changed = read(bindings.scores, children_);
    if (!full_changed && !scores_changed) return;
    const auto depth = bindings.full.combined_depth();
    const auto first = parents_.size() > depth ? std::prev(parents_.end(), depth) : parents_.begin();
    auto& saved = baseline_.records;
    saved.erase(std::remove_if(saved.begin(), saved.end(), [&](const auto& r) {
        return !parents_.count(r.full_step) ||
               (r.combined() ? r.full_step < first->first : !children_.count(r.scores_step));
    }), saved.end());
    // On open and in read-only views, reconstruct the pairs from the two rings.
    std::map<std::string, const cb::TensorData*> by_id;
    for (const auto& [step, frame] : parents_) {
        auto row = cb::read_evaluation_tensor(frame, "single.classification");
        if (row.step != step) continue;
        by_id.emplace(row.id, &frame);
        if (bindings.combined && step >= first->first && std::none_of(saved.begin(), saved.end(),
                [&](const auto& r) { return r.combined() && r.full_id == row.id; }) &&
            cb::read_evaluation_tensor(frame, "single.occlusion").tensor.valid()) {
            if (auto pair = match(read_full(frame), frame)) accept(std::move(pair));
        }
    }
    std::map<std::string, Parent> decoded;
    for (const auto& [step, frame] : children_) {
        auto reply = cb::read_evaluation_tensor(frame, "reply");
        if (reply.step != step) continue;
        if (std::any_of(saved.begin(), saved.end(),
                        [&](const auto& r) { return r.scores_id == reply.id; })) continue;
        const auto it = by_id.find(reply.parent_id);
        if (it == by_id.end()) continue;
        auto& parent = decoded[it->first];
        if (!parent) parent = read_full(*it->second);
        if (auto pair = match(parent, frame)) accept(std::move(pair));
    }
}

namespace {

bool square_size(int size) {
    return size == 1 || size == 3 || size == 5 || size == 6;
}

const cb::blueprint::Reference target_class{cb::blueprint::Reference::Kind::state, "target_class", {}, {}, {}};

bool same_pair(const Selection& a, const Selection& b) {
    return a == b || (a && b && a->full->id == b->full->id && a->scores.id == b->scores.id);
}

std::vector<float> buffer_pixels(const UiCommandCall& command, const char* key, std::size_t count = 1) {
    const auto buffer = command.buffers.find(key);
    if (command.buffers.size() != count || buffer == command.buffers.end() || !buffer->second ||
        buffer->second->size() != 784 * sizeof(float)) return {};
    std::vector<float> values(784);
    std::memcpy(values.data(), buffer->second->data(), buffer->second->size());
    for (float value : values)
        if (!std::isfinite(value)) return {};
    return values;
}

json stroke_input_props(const cb::StrokeInput& input) {
    json o = {{"serial", input.serial}, {"window", input.window}, {"gesture", input.gesture}, {"action", input.action},
              {"begins", input.begins()}, {"erase", input.erase}, {"radius", input.radius}, {"digit", input.digit},
              {"points", json::array()}};
    for (const auto& [x, y] : input.points) {
        o["points"].push_back(x);
        o["points"].push_back(y);
    }
    return o;
}

bool echoes(const UiCommandCall& command, const Full& full) {
    const auto& input = full.slots.at("eval_input");
    const auto& bytes = *command.buffers.at("values");
    return input.nbytes() == bytes.size() && !std::memcmp(input.data(), bytes.data(), bytes.size());
}

// Remove only the controller's inputs. Other effects stay with the replay
// until the display checks the dispatch snapshot at publication.
template<class T, class Predicate>
std::vector<T> take_inputs(std::vector<T>& output, Predicate owned) {
    const auto first = std::stable_partition(output.begin(), output.end(),
                                             [&](const auto& value) { return !owned(value); });
    std::vector<T> inputs(std::make_move_iterator(first), std::make_move_iterator(output.end()));
    output.erase(first, output.end());
    return inputs;
}

void bind_pair(UiFrameInput& input, const Selection& pair) {
    // Do not leave a second route to the independently resolved live slots.
    input.source_resolver = {};
    input.raw_sources.clear();
    input.bound_sources.clear();
    input.slot_to_source.erase("eval_reply_legacy");
    input.tensors.erase("eval_reply_legacy");
    for (const auto& [slot, source] : input.slot_to_source) {
        if (slot == "conv1_filters") continue;
        if (!roles.count(slot) && slot != "eval_reply") continue;
        input.tensors.erase(slot);
        caliper::BoundSource bound{source, slot, caliper::SourceState::pending, {}, true, false, {}, {}};
        if (pair) {
            const bool child = slot == "eval_reply";
            const auto& t = child ? pair->scores.tensor : pair->full->slots.at(slot);
            bound.state = caliper::SourceState::ready;
            const auto step = child ? *pair->scores.step : pair->full->step;
            if (step >= 0) bound.step = step;
            bound.evaluation_id = child ? pair->scores.id : pair->full->id;
            if (child) bound.parent_evaluation = pair->scores.parent_id;
            auto& raw = input.raw_sources[slot];
            raw.source_id = source;
            raw.serial = input.source_revision;
            raw.step = step;
            raw.dtype = UiRawDType::f32;
            raw.shape = t.shape();
            raw.data = t.data();
            raw.byte_len = t.nbytes();
            raw.owner = t.storage_owner();
        }
        input.bound_sources.push_back(std::move(bound));
    }
}

}  // namespace

bool advance_evaluation(cb::CommandInvocation& poll, const Receipt& receipt, const cb::CommandResult& result) {
    if (result.ok && result.result().value("pending", false)) {
        poll.args = {{"request_id", result.result().at("request_id")}};
        return true;
    }
    if (receipt) {
        // Only a poll has a transport ID. A full queue never ran that poll.
        if (result.error.code == caliper_codes::kCommandQueueFull && poll.args.contains("request_id")) return true;
        *receipt = result.ok;
    }
    return false;
}

CommandState Controller::command_state(const BlueprintRuntime& runtime, const cb::CommandInvocation& poll,
                                       const Receipt& receipt, std::uint64_t generation) {
    const bool same_generation = runtime.blueprint_generation() == generation;
    if (!receipt) {
        // Detach ends the evaluation's attachment but can leave the same blueprint open.
        if (!poll.evaluation_owner.empty() && runtime.run_attachment() != poll.evaluation_attachment)
            return CommandState::retired;
        return same_generation ? CommandState::current : CommandState::retired;
    }
    const auto* owner = runtime.stroke_owner(poll);
    const auto& panel = poll.source_panel;
    if (!owner || (panel != owner->bindings.pad && panel != owner->bindings.evidence)) return CommandState::retired;
    const auto& lane = panel == owner->bindings.pad ? owner->full_ : owner->scores_;
    if (!lane || lane->request.receipt != receipt ||
        (owner->bindings.combined && lane->request.command.evaluation_id != poll.evaluation_id))
        return CommandState::retired;
    // A catalog revision can invalidate the notice while the flight still needs its receipt.
    return lane->revoked || !same_generation ? CommandState::drain : CommandState::current;
}

Controller::Controller(Bindings group, cb::StepHistorySource& source, std::optional<Ink> ink)
    : bindings(std::move(group)), history_(bindings, source) { adopt(std::move(ink)); }

Controller::Controller(Bindings group, History::Submit submit, std::optional<Ink> ink)
    : bindings(std::move(group)), history_(bindings, std::move(submit)) { adopt(std::move(ink)); }

void Controller::adopt(std::optional<Ink> ink) {
    if (!ink) return;
    pixels_ = ink->pixels;
    has_ink_ = std::any_of(pixels_.begin(), pixels_.end(), [](float v) { return v > 0; });
    square_ = ink->square;
    revision_ = 1;
    input_serial_ = ink->serial;
    restored_ = std::move(ink);
}

Controller::~Controller() {
    retire_full();
}

std::optional<Ink> Controller::ink() const {
    if (!bindings.combined || !revision_) return {};
    if (restored_) return restored_;   // no draw read it yet
    const bool answered = ink_answered();
    return Ink{pixels_, square_, answered ? live_->full->id : std::string{}, live_ && !answered, input_serial_};
}

void Controller::restore(cb::DataSources* sources) {
    if (!restored_) return;
    const auto ink = *std::exchange(restored_, std::nullopt);
    history_.refresh(bindings, sources);
    // A cleared pad shows no earlier result at the live cursor.
    if (!has_ink_) return;
    live_ = history_.at(std::numeric_limits<std::int64_t>::max());
    if (live_ && live_->full->id == ink.result) {
        live_revision_ = revision_;
        scored_latest_ = live_->full->step;
        return;
    }
    // Another run has no result of this drawing. In the same run, the newest result belongs to an earlier edit, or
    // to a drawing that the person removed.
    if (!ink.earlier) live_.reset();
    need_full_ = true;
    previous_ = bool(live_);
}

std::optional<std::uint64_t> Controller::waiting_revision() const {
    if (need_full_ || (waiting_ && !ink_answered())) return revision_;
    return {};
}

const UiCommandCall* Controller::active_command() const {
    return full_ && full_->watch ? &full_->request.command : nullptr;
}

static void trace(const char* stage, const std::string& item) {
    if (!caliper_load::file) return;
    const auto now = caliper_load::now();
    caliper_load::record(stage, item, now, now);
}

void Controller::admitted(std::shared_ptr<cb::EvaluationWatch> watch) {
    full_->watch = std::move(watch);
    ++submitted_;
    problem_.clear();
    trace("pen.queue", full_->request.command.evaluation_id);
}

void Controller::deferred(const std::optional<cb::EvaluationRoute>& blocked) {
    // Refusal at initial admission never occupied the transport. Only this
    // case can safely keep the same intent and ID for a later submission.
    waiting_ = std::move(full_->request.command);
    full_.reset();
    blocked_ = blocked;
    if (blocked) problem_ = blocked->supported ? "Live stroke evidence is unavailable." : cb::kLiveEvaluationUnsupported;
}

void Controller::retire_full() {
    if (!full_ || full_->revoked) return;
    full_->revoked = true;
    if (full_->watch) {
        trace("pen.suppress", full_->request.command.evaluation_id);
        full_->watch->retire();
    }
}

// A session page gives the route with its frame and passes no sources.
bool Controller::routed(const cb::DataSources* sources) const { return history_.frame_ || sources; }

cb::EvaluationRoute Controller::route(cb::DataSources* sources) const {
    if (history_.frame_) return history_.frame_->lanes.at(bindings.full.catalog).route;
    if (!sources) return {};
    return cb::evaluation_route(sources, bindings.full.catalog.substr(cb::kOwnedSingleEvalPrefix.size()));
}

void Controller::poll_live(cb::DataSources* sources) {
    const auto recover = [&](const cb::EvaluationRoute& now) {
        if (now.supported && now.available &&
            (!blocked_->available || now.connection != blocked_->connection ||
             (now.revision && now.revision != blocked_->revision))) {
            blocked_.reset();
            problem_.clear();
        }
    };
    if (blocked_ && routed(sources)) recover(route(sources));
    if (!full_) return;
    auto& flight = *full_;
    const auto& receipt = *flight.request.receipt;
    if (flight.revoked) {
        if (receipt) full_.reset();
        return;
    }
    if (!flight.watch) return;
    const auto delivery = flight.watch->read();
    const auto& command = flight.request.command;
    const bool rejected = receipt == false || delivery.terminal == false || !delivery.error.empty();
    if (received_) {
        // The accepted subscription can disappear while the GPU prepares
        // another panel. Only the route can invalidate the frozen frame.
        if (!rejected && delivery.frame.valid()) return;
        revoke_scores();
        invalidated = true;
    } else if (!rejected) {
        if (receipt != true || !delivery.frame.valid()) return;
        auto parent = read_full(delivery.frame, !delivery.stamp);
        if (parent && parent->id == command.evaluation_id && echoes(command, *parent) &&
            (!delivery.stamp || (*delivery.stamp >= 0 && *delivery.stamp == parent->step))) {
            auto result = match(parent, delivery.frame);
            if (result && result->square == square_ &&
                result->scores.tensor.element(0) == command.args.at("tag").get<double>()) {
                received_ = Completion{std::move(result), command.evaluation_run, flight.latest,
                                       delivery.stamp.has_value()};
                return;
            }
        }
    }
    // A lost frame can precede the control result. Suppress it now but
    // keep the lane and its original poll until the control drains.
    retire_full();
    if (receipt) full_.reset();
    const auto now = route(sources);
    if (routed(sources) && !now.connection) {
        // The model ended. The drawing waits for the next model, and no notice is due.
        problem_.clear();
        need_full_ = !waiting_ && !ink_answered();
        return;
    }
    if (!now.supported) problem_ = cb::kLiveEvaluationUnsupported;
    else if (!delivery.error.empty()) problem_ = delivery.error;
    else problem_ = rejected ? "The model refused live stroke evidence." : "The stroke result is incomplete.";
    if (!waiting_ && !need_full_) {
        // The replacement may already be open on the first failure poll.
        // Compare it with the watch's subscription, including a first offer
        // that arrived after admission. Never retry on that same subscription.
        blocked_ = now.supported ? cb::EvaluationRoute{true, true, delivery.connection, delivery.sub} : now;
        need_full_ = !ink_answered();
        recover(now);
    }
}

void Controller::poll(std::optional<Flight>& lane, cb::DataSources* sources, float dt) {
    if (!lane) return;
    auto& flight = *lane;
    const auto& request = flight.request.command;
    const bool child = bool(flight.parent);
    const auto& receipt = *flight.request.receipt;
    if (!flight.revoked && !flight.frame.valid()) {
        const auto& catalog = child ? bindings.scores.catalog : bindings.full.catalog;
        const auto latest = std::numeric_limits<std::int64_t>::max();
        auto frame = history_.read(catalog, latest, sources);
        const auto take = [&](const cb::TensorData& packed) {
            if (!packed.valid()) return;
            const auto role = cb::read_evaluation_tensor(packed, child ? "reply" : "single.classification");
            if (role.id == request.evaluation_id) flight.frame = packed;
        };
        if (frame) take(frame->frame);
        if (!flight.frame.valid() && history_.frame_) {
            take(history_.frame_->lanes.at(catalog).served);
        } else if (!flight.frame.valid() && sources) {
            const auto served = sources->read(catalog, {});
            if (!served.error && !served.truncated) take(served.tensor);
        }
    }
    if (!receipt) return;
    if (flight.revoked) {
        lane.reset();
        return;
    }
    // Preserve the legacy retry interval for a lost publication. A pending
    // control is still in flight and cannot start a second request.
    auto& retry = child ? scores_retry_ : full_retry_;
    flight.age += dt;
    bool accepted = false;
    if (*receipt && flight.frame.valid()) {
        if (child) {
            auto pair = match(flight.parent, flight.frame);
            if (pair && pair->square == square_ &&
                pair->scores.tensor.element(0) == request.args.at("tag").get<double>()) {
                // Prepare the draw now. A routed action can still supersede this pair.
                received_ = Completion{std::move(pair), request.evaluation_run, flight.latest};
                accepted = true;
            }
        } else if (auto full = read_full(flight.frame); full && echoes(request, *full)) {
            work_ = std::move(full);
            accepted = true;
        }
    }
    if (!accepted && flight.age < retry) return;
    if (!accepted && !child && has_ink_ && !waiting_) need_full_ = true;
    retry = accepted ? 1 : std::min(30.0, 2 * retry);
    lane.reset();
}

void Controller::accept_scores() {
    if (bindings.combined) {
        // A release can close a gesture without a new pixel or command.
        live_revision_ = waiting_ || need_full_ ? full_->revision : revision_;
        previous_ = false;
        full_->watch->retire();
        full_.reset();
        problem_.clear();
    }
    history_.publish(received_->run, *received_->pair, received_->stamped);
    live_ = std::move(received_->pair);
    scored_latest_ = received_->latest;
    received_.reset();
}

void Controller::revoke_scores() {
    child_.reset();
    if (scores_) scores_->revoked = true;
    if (received_) {
        received_.reset();
        next_ = shown_;
        wanted = current;
    }
}

bool Controller::needs_scores() const {
    // A replacement can need scores while the previous request still occupies the lane.
    if (bindings.combined || !work_) return false;
    const auto& pair = received_ ? received_->pair : live_;
    if (!pair || pair->full->id != work_->id || square_ != pair->square) return true;
    // The scores reply can itself advance the cursor to the step it covers.
    const auto latest = received_ ? received_->latest : scored_latest_;
    return latest != cursor_.latest && pair->scores.step != cursor_.latest;
}

bool Controller::ink_answered() const {
    return bindings.combined && live_ && live_revision_ == revision_ && live_->square == square_;
}

// The cursor follows the streamed views, and no view has to arrive at the last step. The run states
// each step, but only about once each second. The newer of the two finds each step and the last one.
std::int64_t Controller::newest_step() const {
    return bindings.combined && run_step_ ? std::max(cursor_.latest, *run_step_) : cursor_.latest;
}

// The same drawing needs a new evaluation when the run has a newer step than the shown result. The
// reply to one request permits the next, thus the model sets the rate. The step of the last request
// prevents a second request for the same step.
bool Controller::step_due() const {
    if (!has_ink_ || !ink_answered() || full_ || waiting_ || received_) return false;
    const auto newest = newest_step();
    return newest > live_->full->step && newest > scored_latest_;
}

void Controller::change_square(int square) {
    square_ = square;
    if (bindings.combined) {
        retire_full();
        revoke_scores();
        blocked_.reset();
        problem_.clear();
        if (live_ && live_->square != square_) previous_ = true;
        if (waiting_) waiting_->args["expand"]["occlude"]["size"] = square_;
        else need_full_ = has_ink_ || (!revision_ && live_);
        return;
    }
    revoke_scores();
    if (!cursor_.live || !live_ || !writable_ || pad_stopped_ || evidence_stopped_) return;
    // Reopen alone needs no command. The first Square change can reuse
    // the retained model input without creating a pad edit.
    if (!revision_ && !work_) {
        work_ = live_->full;
    } else if (wanted != current) {
        live_ = next_ = shown_;
        wanted = current;
    }
}

bool Controller::updating() const {
    // With no model, an old result is not on its way to a new one.
    if (!connected_ && live_) return false;
    return writable_ && cursor_.live && !pad_stopped_ && !blocked_ &&
        (need_full_ || (!ink_answered() && (waiting_ || (full_ && !full_->revoked))) ||
         (scores_ && !scores_->revoked) ||
         (!evidence_stopped_ && needs_scores()));
}

void Controller::replace() {
    retire_full();
    revoke_scores();
    blocked_.reset();
    problem_.clear();
    work_.reset();
    waiting_.reset();
    need_full_ = false;
    invalidated = true;
}

bool Controller::begin(cb::DataSources* sources, int square, bool writable, bool pad_stopped,
                       bool evidence_stopped, float dt, std::optional<std::int64_t> run_step) {
    writes.clear();
    follow.clear();
    edit_.reset();
    invalidated = false;
    const auto cursor = history_.cursor();
    const bool moved = !same_cursor();
    cursor_ = cursor;
    if (moved) {
        ++epoch_;
        close_strokes();
        child_.reset();
    }
    writable_ = writable;
    run_step_ = run_step;
    // The connection states what the model supports. Before that, a drawing waits and nothing is sent.
    connected_ = !bindings.combined || !routed(sources) || route(sources).connection != 0;
    if (!connected_ && waiting_) {
        waiting_.reset();
        need_full_ = true;
    }
    restore(sources);
    if (pad_stopped && !pad_stopped_) {
        // The stopped host retains its own body. The group can show a
        // historical pair here, independently of the last live result.
        replace();
        close_strokes();
        ++epoch_;
    }
    if (!pad_stopped && pad_stopped_)
        need_full_ = has_ink_ && (!bindings.combined || !live_ || live_revision_ != revision_ || live_->square != square_);
    pad_stopped_ = pad_stopped;
    evidence_stopped_ = evidence_stopped;
    if (evidence_stopped && !bindings.combined) revoke_scores();
    if (square_size(square) && square_ != square) change_square(square);
    // A scores request can own the live result before the first pad edit.
    const bool discover = !revision_ && !work_;
    if (discover) history_.refresh(bindings, sources);
    if (discover && !pad_stopped) {
        if (auto previous = history_.at(std::numeric_limits<std::int64_t>::max(), live_)) live_ = previous;
    }
    if (bindings.combined) poll_live(sources);
    else {
        poll(full_, sources, dt);
        poll(scores_, sources, dt);
    }
    // Scrub retires live actions. A valid completion still belongs to the run.
    if (!cursor.live && received_) accept_scores();
    auto selected = cursor.live ? (received_ ? received_->pair : live_) : history_.at(cursor.step, next_);
    const bool missing = !cursor.live && !selected;
    if (missing) selected = shown_;
    // Pin the candidate across draws. New live work cannot outrun its upload.
    if (moved || missing != missing_ || (!cursor.live && !same_pair(selected, next_)) ||
        (wanted == current && !same_pair(selected, shown_))) {
        next_ = std::move(selected);
        wanted = !moved && missing == missing_ && same_pair(next_, shown_) ? current : ++serial_;
        missing_ = missing;
    }
    return moved;
}

bool Controller::same_cursor() const {
    const auto cursor = history_.cursor();
    return cursor.live == cursor_.live && (cursor.live || cursor.step == cursor_.step);
}

void Controller::prepare(UiFrameInput& input, bool previous, const cb::ValueStore* store) const {
    const auto& pair = previous ? shown_ : next_;
    const bool takes_ink = writable_ && input.can_evaluate && !input.viewer_only && !pad_stopped_;
    const bool request = takes_ink && cursor_.live;
    input.source_revision = previous ? current : wanted;
    input.cursor.live = cursor_.live;
    auto& pen = input.props["stroke"];
    pen = {{"epoch", epoch_}, {"updating", updating() || missing_ || (previous && preparing())}, {"missing", missing_}};
    const auto filter = std::find_if(input.bound_sources.begin(), input.bound_sources.end(),
        [](const auto& s) { return s.slot == "conv1_filters"; });
    std::optional<caliper::BoundSource> inset;
    if (filter != input.bound_sources.end() && filter->state == caliper::SourceState::ready &&
        input.tensors.count(filter->slot) && !input.tensors.at(filter->slot).truncated &&
        input.tensors.at(filter->slot).values.size() == 32 * 9 &&
        (cursor_.live || !filter->step || *filter->step <= cursor_.step)) inset = *filter;
    bind_pair(input, pair);
    pen["filter"] = bool(inset);
    if (inset) input.bound_sources.push_back(std::move(*inset));
    if (input.panel_id == bindings.pad) {
        pen["revision"] = revision_;
        pen["pixels"] = pixels_;
        pen["request_full"] = request && connected_ && (need_full_ || step_due()) && !blocked_ && !waiting_ &&
            (!full_ || bindings.combined);
        if (bindings.combined) {
            pen["connected"] = connected_;
            pen["square"] = square_;
            pen["submitted"] = submitted_;
            pen["gesture"] = gesture();
            if (bindings.pages) {
                pen["serial"] = input_serial_;
                pen["rasters"] = rasters_;
                pen["strokes"] = json::array();
                for (const auto& s : strokes_)
                    pen["strokes"].push_back({{"window", s.window}, {"gesture", s.gesture}, {"x", s.x}, {"y", s.y}});
                pen["input"] = json::array();
                if (input_ && takes_ink)
                    for (const auto& item : *input_)
                        if (item.serial > input_serial_) pen["input"].push_back(stroke_input_props(item));
            } else if (!strokes_.empty()) pen["backup"] = rasters_.front();
            if (!revision_ && live_ && pen.at("request_full") == true) {
                std::vector<float> values(784);
                const auto& input = live_->full->slots.at("eval_input");
                std::memcpy(values.data(), input.data(), input.nbytes());
                pen["retained_input"] = std::move(values);
            }
        }
    } else if (input.panel_id == bindings.evidence) {
        pen["target_version"] = store ? store->version(target_class) : 0;
        if (local_target_) input.states["target_class"] = *local_target_;
        if (request && !evidence_stopped_ && !scores_ && needs_scores()) {
            const auto& tensor = work_->slots.at("eval_input");
            std::vector<float> values(784);
            std::memcpy(values.data(), tensor.data(), tensor.nbytes());
            pen["work"] = {{"id", work_->id}, {"size", square_}, {"values", values}};
        }
    }
}

std::uint64_t Controller::gesture() const {
    for (const auto& stroke : strokes_)
        if (stroke.window.empty()) return stroke.gesture;
    return 0;
}

void Controller::close_strokes() {
    strokes_.clear();
    rasters_.clear();
}

cb::PageInk Controller::page_ink() const {
    cb::PageInk ink;
    ink.panel = bindings.pad;
    ink.pixels = pixels_;
    ink.writable = writable_ && !pad_stopped_;
    ink.updating = updating() || missing_;
    ink.missing = missing_;
    ink.connected = connected_;
    ink.serial = input_serial_;
    for (const auto& stroke : strokes_)
        if (!stroke.window.empty()) ink.open.insert(stroke.window);
    return ink;
}

std::optional<Controller::Edit> Controller::read_edit(const UiCommandCall& command) const {
    const auto& args = command.args;
    const auto number = [](const json& o, const char* key) { return o.contains(key) && o.at(key).is_number(); };
    if (!args.contains("revision") || args.at("revision") != revision_ + 1 || !args.contains("replaced") ||
        !args.at("replaced").is_boolean() || !args.contains("strokes") || !number(args, "serial")) return {};
    Edit edit;
    // A cancel, a button and a stamp replace the drawing, thus an evaluation of the ink before them is of no use.
    edit.action = args.at("replaced").get<bool>() ? "cancel" : "ink";
    edit.serial = args.at("serial").get<std::uint64_t>();
    if (edit.serial < input_serial_) return {};
    // An empty Luau table is an object here.
    const auto& strokes = args.at("strokes");
    if (!strokes.empty() && !strokes.is_array()) return {};
    for (const auto& s : strokes) {
        if (!s.is_object() || !s.contains("window") || !s.at("window").is_string() || !number(s, "gesture") ||
            !number(s, "x") || !number(s, "y")) return {};
        edit.strokes.push_back({s.at("window").get<std::string>(), s.at("gesture").get<std::uint64_t>(),
                                s.at("x").get<double>(), s.at("y").get<double>()});
    }
    // The app window and one page can draw at the same time (Session::Impl::stroke_input).
    if (edit.strokes.size() > 2) return {};
    const std::size_t rasters = std::size_t(1) << edit.strokes.size();
    const auto raw = command.buffers.find("raw");
    if (command.buffers.size() != 1 || raw == command.buffers.end() || !raw->second ||
        raw->second->size() != rasters * 784 * sizeof(float)) return {};
    for (std::size_t i = 0; i < rasters; ++i) {
        std::vector<float> values(784);
        std::memcpy(values.data(), raw->second->data() + i * 784 * sizeof(float), 784 * sizeof(float));
        if (!std::all_of(values.begin(), values.end(), [](float v) { return v >= 0 && v <= 1; })) return {};
        if (i) edit.rasters.push_back(std::move(values));
        else edit.pixels = std::move(values);
    }
    return edit;
}

std::optional<Controller::Edit> Controller::read_gesture_edit(const UiCommandCall& command) const {
    const auto& args = command.args;
    if (!args.contains("revision") || args.at("revision") != revision_ + 1 ||
        !args.contains("action") || !args.at("action").is_string() ||
        !args.contains("gesture") || !args.at("gesture").is_number_integer() || args.at("gesture") < 0)
        return {};
    Edit edit;
    edit.serial = input_serial_;
    edit.action = args.at("action").get<std::string>();
    const auto& action = edit.action;
    const bool button = action == "stamp" || action == "clear" || action == "center";
    if (!button && action != "ink" && action != "release" && action != "cancel") return {};
    if (button != (args.at("gesture") == 0)) return {};
    edit.pixels = buffer_pixels(command, "raw", bindings.combined ? 2 : 1);
    const auto& raw = edit.pixels;
    if (raw.empty() || std::any_of(raw.begin(), raw.end(), [](float v) { return v < 0 || v > 1; })) return {};
    if (action == "clear" && std::any_of(raw.begin(), raw.end(), [](float v) { return v != 0; })) return {};
    if (!bindings.combined) return edit;
    const auto number = args.at("gesture").get<std::uint64_t>();
    auto backup = buffer_pixels(command, "backup", 2);
    if (backup.empty() || std::any_of(backup.begin(), backup.end(), [](float v) { return v < 0 || v > 1; })) return {};
    const auto open = gesture();
    if (!button && ((open && (number != open || backup != rasters_.front())) || (!open && backup != pixels_) ||
                    (action == "cancel" && raw != backup))) return {};
    if (action == "ink") {
        edit.strokes.push_back({{}, number});
        edit.rasters.push_back(std::move(backup));
    }
    return edit;
}

bool Controller::intake(const UiFrameInput& input, UiPanelDrawOutput& out, int stamp, const cb::ValueStore* store,
                        std::optional<int> target) {
    const bool pad = input.panel_id == bindings.pad;
    if (!bindings.combined && !pad && input.panel_id != bindings.evidence) return false;
    auto commands = take_inputs(out.commands, [this](const auto& cmd) {
        return cmd.name == "stroke.edit" ||
               (cmd.name == "run.eval" && (bindings.combined ||
                                          (cmd.buffers.count("values") && cmd.args.contains("shape"))));
    });
    out.commands_queued = out.commands.size();
    if (!pad && input.panel_id != bindings.evidence) return false;
    auto changes = take_inputs(out.state_writes, [pad](const auto& write) {
        return pad ? write.id == "stamp_digit" : write.id == "square_size" || write.id == "target_class";
    });
    auto cursor = take_inputs(out.cursor_writes, [pad](const auto& write) {
        return pad && write.kind == UiCursorWrite::Kind::set && write.live == true &&
               !write.step && !write.speed && write.playing != true;
    });
    if (!out.error.ok() || !input.props.contains("stroke") || input.run != history_.run() ||
        input.cursor.live != cursor_.live ||
        (!cursor_.live && input.cursor.step != cursor_.step)) return false;
    const auto& pen = input.props.at("stroke");
    if (pen.at("epoch") != epoch_) return false;
    bool taken = false;
    const bool writable = writable_ && input.can_evaluate && !input.viewer_only && !pad_stopped_;
    if (pad) {
        if (!writable || pen.at("revision") != revision_) return false;
        for (const auto& command : commands) {
            if (command.name != "stroke.edit") continue;
            auto edit = bindings.pages ? read_edit(command) : read_gesture_edit(command);
            if (!edit) return false;
            if (!cursor_.live) {
                // Input for a gesture that the cursor move closed paints nothing, thus the cursor stays.
                edit->late = bindings.pages && cursor.empty() && edit->pixels == pixels_ && edit->strokes.empty();
                if (!edit->late && cursor.size() != 1) return false;
                follow = std::move(cursor);
            }
            const bool reset = std::any_of(changes.begin(), changes.end(),
                [](const auto& w) { return w.id == "stamp_digit" && w.value == -1; });
            // A newer external stamp supersedes the dispatched one.
            if (reset && input.states.value("stamp_digit", -1) != stamp) {
                follow.clear();
                invalidated = true;
                return false;
            }
            if (!bindings.combined && edit->action == "release" && edit->pixels == pixels_ && cursor_.live) return false;
            edit->reset_stamp = reset;
            edit_ = std::move(edit);
            taken = true;
            break;
        }
    } else {
        if (evidence_stopped_) return false;
        for (const auto& write : changes) {
            // state.set records Luau numbers as doubles.
            if (!write.value.is_number() || write.value < -1 || write.value > 9) continue;
            const int value = write.value.get<int>();
            if (write.value != value) continue;
            if (write.id == "target_class" && input.source_revision == current) {
                // Drop the worker's map as well as its write if the visible pin is obsolete.
                invalidated = true;
                if (writable && cursor_.live) {
                    if (store && pen.at("target_version") != store->version(target_class)) continue;
                    if (store && !local_target_ && input.states.value("target_class", -1) != store->value(target_class))
                        continue;
                    if (target && !local_target_ && input.states.value("target_class", -1) != *target) continue;
                    local_target_.reset();
                    writes.push_back(write);
                } else local_target_ = value;
                taken = true;
            }
            if (write.id == "square_size" && writable && cursor_.live && square_size(value) &&
                input.states.contains("square_size") && input.states.at("square_size") == square_ && value != square_) {
                writes.push_back(write);
                change_square(value);
                invalidated = taken = true;
            }
        }
    }
    if (!writable || !cursor_.live) return taken;
    for (auto& cmd : commands) {
        if (cmd.name != "run.eval" || cmd.evaluation_id.empty() || cmd.evaluation_run != input.run ||
            !cmd.args.contains("shape") || cmd.args.at("shape") != json::array({1, 1, 28, 28}) ||
            buffer_pixels(cmd, "values").empty()) continue;
        if (pad) {
            if (!cmd.parent_evaluation.empty()) continue;
            if (bindings.combined) {
                const json expected = {{"shape", {1, 1, 28, 28}}, {"reply", "full"}, {"tag", 1},
                    {"expand", {{"occlude", {{"size", pen.at("square")}, {"stride", 1}, {"fill", 0}}}}}};
                if (cmd.args != expected || !cmd.args.at("tag").is_number_integer()) continue;
                // An Evidence action can finish before or after this pad draw.
                cmd.args["expand"]["occlude"]["size"] = square_;
                if (!edit_ && !revision_ && live_ && !echoes(cmd, *live_->full)) continue;
            } else if (cmd.args.size() != 1) continue;
            if (edit_) edit_->intent = std::move(cmd);
            else if ((need_full_ || step_due()) && pen.at("request_full") == true) {
                waiting_ = std::move(cmd);
                need_full_ = false;
            }
        } else if (pen.contains("work") && !scores_ && needs_scores() && cmd.parent_evaluation == work_->id &&
                   echoes(cmd, *work_) &&
                   cmd.args.contains("tag") && cmd.args.at("tag").is_number_integer() &&
                   cmd.args.contains("key") && cmd.args.at("key") == "evidence" &&
                   cmd.args.contains("reply") && cmd.args.at("reply") == "scores" &&
                   cmd.args.contains("expand") && cmd.args.at("expand") ==
                       json{{"occlude", {{"size", square_}, {"stride", 1}, {"fill", 0}}}}) {
            child_ = std::move(cmd);
        }
    }
    return taken;
}

void Controller::accept_input(bool followed) {
    if (!edit_) return;
    if (edit_->late) {
        ++revision_;
        input_serial_ = edit_->serial;
        edit_.reset();
        return;
    }
    if (!cursor_.live && !followed) {
        if (bindings.combined) ++epoch_;
        return;
    }
    auto& edit = *edit_;
    if (followed) {
        cursor_.live = true;
        next_ = shown_;
        wanted = current;
        invalidated = true;
    }
    if (edit.reset_stamp) writes.push_back({"stamp_digit", -1});
    ++revision_;
    if (bindings.combined) {
        strokes_ = std::move(edit.strokes);
        rasters_ = std::move(edit.rasters);
        input_serial_ = edit.serial;
        if (caliper_load::file) trace("pen.edit", std::to_string(revision_));
        // A release acknowledges the gesture even when the last dab did
        // not change a pixel. Keep the exact intent already in the lane.
        // The input of a page can also end with the same pixels.
        if ((edit.action == "release" || (bindings.pages && edit.action == "ink")) && edit.pixels == pixels_) {
            if (live_revision_ == revision_ - 1) live_revision_ = revision_;
            edit_.reset();
            return;
        }
        blocked_.reset();
        problem_.clear();
        if (edit.intent) edit.intent->args["expand"]["occlude"]["size"] = square_;
    }
    pixels_ = std::move(edit.pixels);
    has_ink_ = std::any_of(pixels_.begin(), pixels_.end(), [](float v) { return v > 0; });
    if (!has_ink_ || edit.action == "stamp" || edit.action == "center" || edit.action == "cancel") {
        replace();
        previous_ = bindings.combined && has_ink_ && live_;
        if (!has_ink_) {
            live_.reset();
            if (bindings.combined) history_.claim(history_.run());
        } else if (!followed && !bindings.combined) live_ = shown_;
        next_ = shown_;
        wanted = current;
    }
    waiting_ = has_ink_ && !followed && connected_ ? std::move(edit.intent) : std::nullopt;
    need_full_ = has_ink_ && !waiting_;
    if (!connected_) previous_ = has_ink_ && live_;
    edit_.reset();
}

void Controller::fail(const std::string& panel) {
    if (panel == bindings.pad) {
        ++epoch_;
        close_strokes();
        edit_.reset();
        follow.clear();
    }
    if (panel == bindings.evidence) child_.reset();
}

bool Controller::ready(const Placements& places) const {
    for (const auto& [id, place] : places)
        if (place.active() && (place.pending() || !place.ready(wanted))) return false;
    return true;
}

void Controller::stage(Placements& places, cb::DataSources* sources) {
    if (bindings.combined && received_) poll_live(sources);
    // Intake can span frames. Wait for the input decision, independent of uploads.
    if (!bindings.combined && received_ && std::none_of(places.begin(), places.end(), [](const auto& item) {
            return item.second.active() && item.second.pending();
        })) accept_scores();
    if (invalidated) {
        for (auto& [id, place] : places) place.discard();
    } else if (ready(places) && std::any_of(places.begin(), places.end(),
                                           [](const auto& item) { return item.second.active(); })) {
        if (bindings.combined && received_ && same_pair(next_, received_->pair)) {
            trace("pen.ready", received_->pair->full->id);
            accept_scores();
        }
        shown_ = next_;
        current = wanted;
    }
    // Install every replay before committing even the first panel's effects.
    for (auto& [id, place] : places) {
        const auto* retained = place.stage(current);
        // A new action or a failed placement can defer the group after the
        // pad drew. Leave its worker free to draw ink over the old result.
        if (bindings.combined && id == bindings.pad && current != wanted && !place.publishing())
            place.discard();
        // The piece supplies its own absence text once it draws the miss.
        if (retained && (place.mark_previous || (missing_ && shown_)))
            place.mark_previous = !retained->props.at("stroke").at("missing").get<bool>();
        if (previous_ && cursor_.live && shown_) place.mark_previous = true;
    }
}

std::optional<Request> Controller::submit(const std::string& panel) {
    if (received_ || invalidated || current != wanted || !writable_ || !cursor_.live || pad_stopped_ || blocked_)
        return {};
    if (bindings.combined && panel != bindings.pad) return {};
    const bool child = panel == bindings.evidence;
    if (!child && panel != bindings.pad) return {};
    auto& lane = child ? scores_ : full_;
    auto& intent = child ? child_ : waiting_;
    if (lane || !intent) return {};
    if (child && (evidence_stopped_ || !needs_scores() || intent->parent_evaluation != work_->id)) return {};
    if (!history_.claim(intent->evaluation_run, live_)) return {};
    Request request{std::move(*intent), std::make_shared<std::optional<bool>>()};
    intent.reset();
    lane = Flight{request, child ? work_ : Parent{}, newest_step(), {}};
    lane->revision = revision_;
    return request;
}

}  // namespace caliper_host::stroke
