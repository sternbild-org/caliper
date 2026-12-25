// A piece request stays pending until the frame thread can take its reply.
#include "app/builder/builder_pane_pieces.h"

#include "app/builder/builder_pane.h"
#include "app/builder/builder_port.h"
#include "runtime/ui/control_press.h"

#include <core/blueprint/format.h>
#include <imgui.h>

#include <chrono>
#include <cstdio>
#include <utility>

namespace caliper_host {

using nlohmann::json;
namespace bp = caliper_builder::blueprint;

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
    command.origin = origin_;
    if (command.name == "piece.remove") command.group = next_group();
    record_sent(command);
    error_ = {};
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
    else pieces_dirty_ = true;
    return true;
}

void BuilderPieceDialog::propose_fork() {
    const std::string name = pin_.at("name");
    const std::string suffix = "_copy";
    const std::string proposed = name.substr(0, bp::piece_limits::kNameMax - suffix.size()) + suffix;
    std::snprintf(fork_name_.data(), fork_name_.size(), "%s", proposed.c_str());
}

void BuilderPieceDialog::set_source(nlohmann::json source) {
    source_ = std::move(source);
}

void BuilderPieceDialog::prepare_manifest() {
    const auto parsed = bp::piece_from_json_value(source_);
    manifest_ = bp::piece_to_toml(parsed.piece);
}

void BuilderPieceDialog::replace_file(const std::string& part, const char* text) {
    source_.at("files").at(part).get_ref<std::string&>() = text;
}

void BuilderPane::draw_piece_actions() {
    static constexpr const char* titles[] = {"Show Source", "Fork", "New Version", "Remove"};
    static constexpr const char* items[] = {"piece:show", "piece:fork", "piece:new", "piece:remove"};
    bool chosen = false;
    if (ImGui::BeginPopup("Piece Actions")) {
        const bool workspace = piece_dialog_.pin().at("from") == "workspace";
        for (auto action : {PieceAction::source, PieceAction::fork, PieceAction::version, PieceAction::remove}) {
            const bool enabled = workspace || action == PieceAction::source || action == PieceAction::fork;
            const auto index = static_cast<int>(action);
            if (caliper_ui::ControlPress::item(items[index], titles[index], [&](auto id) {
                    return ImGui::MenuItem(id, nullptr, false, enabled);
                }, enabled)) {
                piece_dialog_.choose(action);
                chosen = true;
            }
            piece_item(items[index]);
        }
        ImGui::EndPopup();
    }
    const auto title = titles[static_cast<int>(piece_dialog_.action())];
    if (chosen) {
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
    if (chosen) {
        error_ = {};
        ImGui::OpenPopup(title);
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const auto& pin = piece_dialog_.pin();
    ImGui::Text("%s @ %u (%s)", pin.at("name").get_ref<const std::string&>().c_str(),
                pin.at("version").get<unsigned>(), pin.at("from").get_ref<const std::string&>().c_str());
    ImGui::BeginDisabled(piece_commands_.pending());
    if (piece_dialog_.action() == PieceAction::fork) {
        auto name = piece_dialog_.fork_name();
        caliper_ui::ControlPress::item("piece:name", "Workspace name", [&](auto id) {
            return ImGui::InputText(id, name.data(), name.size());
        });
        piece_dialog_.rename_fork(name);
        piece_item("piece:name");
        if (caliper_ui::pressed("piece:confirm-fork", ImGui::Button("Create Fork"))) fork_piece(pin, piece_dialog_.fork_name().data());
        piece_item("piece:confirm-fork");
    } else if (piece_dialog_.action() == PieceAction::remove) {
        ImGui::TextUnformatted("Remove this version from the workspace?");
        if (caliper_ui::pressed("piece:confirm-remove", ImGui::Button("Remove Version"))) remove_piece(pin);
        piece_item("piece:confirm-remove");
    } else {
        const bool edit = piece_dialog_.action() == PieceAction::version;
        if (ImGui::BeginTabBar("Source files")) {
            auto file_tab = [&](const char* filename, const std::string& source, const std::string* part) {
                const std::string name = std::string("piece:file:") + filename;
                const bool selected = ImGui::BeginTabItem(filename);
                if (caliper_ui::pressed(name, false))
                    ImGui::TabBarQueueFocus(ImGui::GetCurrentContext()->CurrentTabBar, filename);
                piece_item(name);
                if (!selected) return;
                const auto avail = ImGui::GetIO().DisplaySize;
                ImGui::BeginChild("Source", ImVec2(avail.x * 0.55f, avail.y * 0.45f),
                                  ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
                ImGui::TextUnformatted(source.data(), source.data() + source.size());
                ImGui::EndChild();
                if (caliper_ui::pressed("piece:copy-source",
                        ImGui::Button("Copy Source"))) ImGui::SetClipboardText(source.c_str());
                piece_item("piece:copy-source");
                if (part) {
                    ImGui::SameLine();
                    if (caliper_ui::pressed("piece:use-clipboard", ImGui::Button("Use Clipboard"))) {
                        if (const char* text = ImGui::GetClipboardText()) piece_dialog_.replace_file(*part, text);
                    }
                    piece_item("piece:use-clipboard");
                }
                ImGui::EndTabItem();
            };
            file_tab("piece.toml", piece_dialog_.manifest(), nullptr);
            if (auto files = piece_dialog_.source().find("files"); files != piece_dialog_.source().end()) {
                for (auto& [part, source] : files->items()) {
                    const auto file = part == "ui" ? "ui.luau" : part + ".wgsl";
                    file_tab(file.c_str(), source.get_ref<const std::string&>(), edit ? &part : nullptr);
                }
            }
            ImGui::EndTabBar();
        }
        if (edit) {
            if (caliper_ui::pressed("piece:confirm-version",
                    ImGui::Button("Create Version"))) new_piece_version(pin, piece_dialog_.source());
            piece_item("piece:confirm-version");
        }
    }
    if (error_) {
        ImGui::TextWrapped("%s", error_.message.c_str());
        piece_item("piece:refusal");
    }
    if (caliper_ui::pressed("piece:close", ImGui::Button(piece_dialog_.action() == PieceAction::source ? "Close" : "Cancel")) || piece_commands_.changed())
        ImGui::CloseCurrentPopup();
    piece_item("piece:close");
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

}  // namespace caliper_host
