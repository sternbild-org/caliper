// A piece request stays pending until the frame thread can take its reply.
#include "app/builder/builder_pane_pieces.h"

#include "app/builder/builder_pane.h"
#include "app/builder/builder_port.h"
#include "app/builder/builder_piece_dialog_draw.h"

#include <chrono>
#include <utility>

namespace caliper_host {

using nlohmann::json;

void BuilderPieceCommands::submit(BuilderPort& port, caliper_builder::CommandInvocation command) {
    reading_ = command.name == "piece.show";
    source_ready_ = changed_ = false;
    reply_ = port.submit(std::move(command));
}

std::optional<caliper_builder::CommandResult> BuilderPieceCommands::finish() {
    if (!reply_ || reply_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    auto reply = reply_->get();
    reply_.reset();
    if (reply.ok) {
        if (reading_) source_ready_ = true;
        else changed_ = true;
    }
    return reply;
}

bool BuilderPieceCommands::take_source() {
    if (!source_ready_) return false;
    source_ready_ = false;
    return true;
}

bool BuilderPane::run_piece_command(const char* name, json args) {
    if (blocked() || piece_commands_.pending()) return false;
    caliper_builder::CommandInvocation command;
    command.name = name;
    command.args = std::move(args);
    command.origin = inputs_.origin();
    if (command.name == "piece.remove") command.group = next_group();
    inputs_.record_sent(command);
    inputs_.set_error({});
    piece_commands_.submit(*port_, std::move(command));
    if (!finish_piece_command()) return piece_commands_.pending();
    update();
    return true;
}

bool BuilderPane::show_piece_source(const json& pin) {
    return run_piece_command("piece.show", pin);
}

bool BuilderPane::fork_piece(json pin, const std::string& name) {
    pin["as"] = name;
    return run_piece_command("piece.copy", std::move(pin));
}

bool BuilderPane::new_piece_version(const json& pin, json piece) {
    piece["name"] = pin.at("name");
    piece.erase("hash");
    piece.erase("version");
    return run_piece_command("piece.update", {{"piece", std::move(piece)}, {"base_version", pin.at("version")}});
}

bool BuilderPane::remove_piece(const json& pin) {
    return run_piece_command("piece.remove", pin);
}

bool BuilderPane::finish_piece_command() {
    auto reply = piece_commands_.finish();
    if (!reply) return false;
    if (!reply->ok) return refuse(std::move(reply->error));
    if (piece_commands_.reading()) piece_dialog_.set_source(std::move(reply->result().at("piece")));
    else piece_list_.invalidate();
    return true;
}

void BuilderPane::draw_piece_actions() {
    const auto item = [this](const std::string& name) { piece_item(name); };
    const auto action = piece_dialog_draw::menu(piece_dialog_, item);
    bool chosen = action.has_value();
    if (action) {
        piece_dialog_.choose(*action);
        piece_commands_.clear_change();
        if (piece_dialog_.action() == PieceAction::source || piece_dialog_.action() == PieceAction::version) {
            show_piece_source(piece_dialog_.pin());
            chosen = false;
        } else if (piece_dialog_.action() == PieceAction::fork) {
            piece_dialog_.propose_fork();
        }
    }
    if (piece_commands_.take_source()) {
        piece_dialog_.prepare_manifest();
        chosen = true;
    }
    if (chosen) inputs_.set_error({});
    const auto confirm = [this] {
        const auto& pin = piece_dialog_.pin();
        switch (piece_dialog_.action()) {
            case PieceAction::fork: fork_piece(pin, piece_dialog_.fork_name().data()); break;
            case PieceAction::remove: remove_piece(pin); break;
            case PieceAction::version: new_piece_version(pin, piece_dialog_.source()); break;
            case PieceAction::source: break;
        }
    };
    if (piece_dialog_draw::draw(piece_dialog_, chosen, piece_commands_.pending(), item, confirm))
        piece_dialog_draw::finish(piece_dialog_.action(), error(), piece_commands_.changed(), item);
}

}  // namespace caliper_host
