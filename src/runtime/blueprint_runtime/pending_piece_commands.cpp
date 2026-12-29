// The frame thread submits piece commands and polls without a wait.
#include "runtime/blueprint_runtime/pending_piece_commands.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"

#include <core/session/evaluation_scope.h>
#include <core/session/intervene_commands.h>
#include <core/session/page_snapshot.h>
#include <core/session/session.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace caliper_host {
namespace cb = caliper_builder;

void PendingPieceCommands::session_changed() {
    commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
        [](const auto& command) { return command.combined; }), commands_.end());
}

void PendingPieceCommands::before_draw(cb::Session& session, BlueprintRuntime& runtime, const cb::PageFrame* page) {
    advance(session, runtime, page, true);
}

void PendingPieceCommands::advance(cb::Session& session, BlueprintRuntime& runtime, const cb::PageFrame* page,
                                   bool linked) {
    for (auto it = commands_.begin(); it != commands_.end();) {
        if (bool(it->receipt) != linked) {
            ++it;
            continue;
        }
        const auto state = stroke::Controller::command_state(runtime, it->poll, it->receipt, it->generation);
        // A retired display cannot receive a notice. Its original
        // request still needs the terminal poll on this attachment.
        if (state == stroke::CommandState::retired && (!it->combined || !page ||
            page->run_attachment != it->poll.evaluation_attachment ||
            page->run != it->poll.evaluation_run)) {
            it = commands_.erase(it);
            continue;
        }
        if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        const auto& result = it->result.get();
        if (!it->evaluation_lane.empty() && stroke::advance_evaluation(it->poll, it->receipt, result)) {
            it->result = session.queue().submit(it->poll);
            ++it;
            continue;
        }
        // The combined watch owns its notice. The terminal poll still updates its receipt.
        if (state == stroke::CommandState::current && !it->combined)
            session.note_page_command(it->panel, it->name, result.error);
        it = commands_.erase(it);
    }
}

void PendingPieceCommands::after_draw(cb::Session& session, BlueprintRuntime& runtime, const cb::PageFrame* page) {
    for (auto& uc : runtime.take_ui_commands()) {
        cb::CommandInvocation inv;
        inv.name = std::move(uc.command.name);
        inv.args = std::move(uc.command.args);
        inv.buffers = std::move(uc.command.buffers);
        inv.origin = cb::CommandOrigin::agent;
        inv.client = "piece";
        inv.source_panel = uc.panel_id;
        PieceCommand pending;
        pending.receipt = std::move(uc.receipt);
        pending.panel = uc.panel_id;
        pending.name = inv.name;
        pending.generation = runtime.blueprint_generation();
        if (const auto& bp = runtime.blueprint();
            bp && !bp->evaluation_owner.empty() && !uc.command.evaluation_id.empty()) {
            inv.evaluation_owner = bp->evaluation_owner;
            inv.evaluation_id = std::move(uc.command.evaluation_id);
            inv.parent_evaluation = std::move(uc.command.parent_evaluation);
            inv.evaluation_run = std::move(uc.command.evaluation_run);
            if (page) inv.evaluation_attachment = page->run_attachment;
            const auto key = inv.args.find("key");
            const auto reply = inv.args.find("reply");
            const std::string_view logical = key != inv.args.end() && key->is_string()
                ? std::string_view(key->get_ref<const std::string&>()) : std::string_view{};
            pending.evaluation_lane = cb::evaluation_lane(inv.evaluation_owner, logical,
                                                         reply != inv.args.end() && *reply == "scores");
            pending.poll.name = inv.name;
            pending.poll.origin = inv.origin;
            pending.poll.client = inv.client;
            pending.poll.source_panel = inv.source_panel;
            pending.poll.evaluation_owner = inv.evaluation_owner;
            pending.poll.evaluation_run = inv.evaluation_run;
            pending.poll.evaluation_attachment = inv.evaluation_attachment;
            // A linked flight keeps its own terminal writer until it drains or retires.
            commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
                [&](const PieceCommand& old) {
                    return !old.receipt && old.evaluation_lane == pending.evaluation_lane;
                }),
                commands_.end());
        }
        auto* pen = runtime.stroke_controller();
        pending.combined = pending.receipt && pen && pen->bindings.combined;
        std::shared_ptr<cb::EvaluationWatch> watch;
        if (pending.combined) {
            pending.poll.evaluation_id = inv.evaluation_id;
            if (stroke::Controller::command_state(runtime, pending.poll, pending.receipt,
                    pending.generation) != stroke::CommandState::current) continue;
            auto* sources = &session.data_sources();
            auto route = cb::evaluation_route(sources, pending.evaluation_lane);
            if (route.supported && route.available) {
                watch = cb::watch_evaluation(sources, inv);
                if (!watch) {
                    // A lost slot or refusal can clear before this recheck.
                    // Never block on a replacement that is already usable.
                    const auto current = cb::evaluation_route(sources, pending.evaluation_lane);
                    if (!current.available) route = current;
                }
            }
            if (!watch) {
                pen->deferred(route);
                continue;
            }
        }
        pending.result = session.queue().submit(std::move(inv));
        if (watch) {
            // CommandQueue returns immediate refusal before enqueue.
            // A later refusal to poll must leave this same watch intact.
            if (pending.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
                pending.result.get().error.code == caliper_codes::kCommandQueueFull) {
                watch->retire();
                pen->deferred(std::nullopt);
                continue;
            }
            pen->admitted(std::move(watch));
        }
        commands_.push_back(std::move(pending));
    }
    advance(session, runtime, page, false);
}

}  // namespace caliper_host
