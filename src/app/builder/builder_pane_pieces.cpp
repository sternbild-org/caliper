#include "app/builder/builder_pane.h"
#include "runtime/ui/control_press.h"

#include <core/blueprint/format.h>
#include <imgui.h>

#include <cstdio>

namespace caliper_host {

using nlohmann::json;
namespace bp = caliper_builder::blueprint;

bool BuilderPane::run_piece_command(const char* name, json args) {
    if (blocked() || piece_reply_) return false;
    caliper_builder::CommandInvocation command;
    command.name = name;
    command.args = std::move(args);
    command.origin = origin_;
    if (command.name == "piece.remove") command.group = next_group();
    record_sent(command);
    reading_piece_ = command.name == "piece.show";
    source_ready_ = piece_changed_ = false;
    error_ = {};
    piece_reply_ = port_->submit(std::move(command));
    if (!finish_piece_command()) return piece_reply_.has_value();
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
    if (!piece_reply_ || piece_reply_->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    auto reply = piece_reply_->get();
    piece_reply_.reset();
    if (!reply.ok) return refuse(std::move(reply.error));
    if (reading_piece_) {
        piece_dialog_source_ = std::move(reply.result().at("piece"));
        source_ready_ = true;
    } else {
        pieces_dirty_ = true;
        piece_changed_ = true;
    }
    return true;
}

void BuilderPane::draw_piece_actions() {
    static constexpr const char* titles[] = {"Show Source", "Fork", "New Version", "Remove"};
    static constexpr const char* items[] = {"piece:show", "piece:fork", "piece:new", "piece:remove"};
    bool chosen = false;
    if (ImGui::BeginPopup("Piece Actions")) {
        const bool workspace = piece_menu_pin_.at("from") == "workspace";
        for (auto action : {PieceAction::source, PieceAction::fork, PieceAction::version, PieceAction::remove}) {
            const bool enabled = workspace || action == PieceAction::source || action == PieceAction::fork;
            const auto index = static_cast<int>(action);
            if (caliper_ui::ControlPress::item(items[index], titles[index], [&](auto id) {
                    return ImGui::MenuItem(id, nullptr, false, enabled);
                }, enabled)) {
                piece_action_ = action;
                chosen = true;
            }
            piece_item(items[index]);
        }
        ImGui::EndPopup();
    }
    const auto title = titles[static_cast<int>(piece_action_)];
    if (chosen) {
        piece_changed_ = false;
        if (piece_action_ == PieceAction::source || piece_action_ == PieceAction::version) {
            show_piece_source(piece_menu_pin_);
            chosen = false;
        } else if (piece_action_ == PieceAction::fork) {
            const std::string name = piece_menu_pin_.at("name");
            const std::string suffix = "_copy";
            const std::string proposed = name.substr(0, bp::piece_limits::kNameMax - suffix.size()) + suffix;
            std::snprintf(piece_fork_name_, sizeof piece_fork_name_, "%s", proposed.c_str());
        }
    }
    if (source_ready_) {
        source_ready_ = false;
        const auto parsed = bp::piece_from_json_value(piece_dialog_source_);
        piece_dialog_manifest_ = bp::piece_to_toml(parsed.piece);
        chosen = true;
    }
    if (chosen) {
        error_ = {};
        ImGui::OpenPopup(title);
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const auto& pin = piece_menu_pin_;
    ImGui::Text("%s @ %u (%s)", pin.at("name").get_ref<const std::string&>().c_str(),
                pin.at("version").get<unsigned>(), pin.at("from").get_ref<const std::string&>().c_str());
    ImGui::BeginDisabled(piece_reply_.has_value());
    if (piece_action_ == PieceAction::fork) {
        caliper_ui::ControlPress::item("piece:name", "Workspace name", [&](auto id) {
            return ImGui::InputText(id, piece_fork_name_, sizeof piece_fork_name_);
        });
        piece_item("piece:name");
        if (caliper_ui::pressed("piece:confirm-fork", ImGui::Button("Create Fork"))) fork_piece(pin, piece_fork_name_);
        piece_item("piece:confirm-fork");
    } else if (piece_action_ == PieceAction::remove) {
        ImGui::TextUnformatted("Remove this version from the workspace?");
        if (caliper_ui::pressed("piece:confirm-remove", ImGui::Button("Remove Version"))) remove_piece(pin);
        piece_item("piece:confirm-remove");
    } else {
        const bool edit = piece_action_ == PieceAction::version;
        if (ImGui::BeginTabBar("Source files")) {
            auto file_tab = [&](const char* filename, std::string& source, bool replace) {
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
                if (replace) {
                    ImGui::SameLine();
                    if (caliper_ui::pressed("piece:use-clipboard", ImGui::Button("Use Clipboard"))) {
                        if (const char* text = ImGui::GetClipboardText()) source = text;
                    }
                    piece_item("piece:use-clipboard");
                }
                ImGui::EndTabItem();
            };
            file_tab("piece.toml", piece_dialog_manifest_, false);
            if (auto files = piece_dialog_source_.find("files"); files != piece_dialog_source_.end()) {
                for (auto& [part, source] : files->items()) {
                    const auto file = part == "ui" ? "ui.luau" : part + ".wgsl";
                    file_tab(file.c_str(), source.get_ref<std::string&>(), edit);
                }
            }
            ImGui::EndTabBar();
        }
        if (edit) {
            if (caliper_ui::pressed("piece:confirm-version",
                    ImGui::Button("Create Version"))) new_piece_version(pin, piece_dialog_source_);
            piece_item("piece:confirm-version");
        }
    }
    if (error_) {
        ImGui::TextWrapped("%s", error_.message.c_str());
        piece_item("piece:refusal");
    }
    if (caliper_ui::pressed("piece:close", ImGui::Button(piece_action_ == PieceAction::source ? "Close" : "Cancel")) || piece_changed_)
        ImGui::CloseCurrentPopup();
    piece_item("piece:close");
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

}  // namespace caliper_host
